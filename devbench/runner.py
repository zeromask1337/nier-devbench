"""One persistent compatdata prefix, one private Gamescope and game scope per run."""
from contextlib import contextmanager, closing
import ctypes as c
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import select
import shutil
import subprocess
import tempfile
import time
from uuid import uuid4

from .nvr_ops import (EXE, FPS_FILES, GAME, LAB, LIVE, STATE_ROOT, STEAM,
                      copy_runtime, state_dir, tool_env)

PROJECT = Path(__file__).resolve().parents[1]
LAYERS = PROJECT / "layers"
COMMON = STEAM / "steamapps/common"
PROTON = COMMON / "Proton 11.0"
RUNTIME = COMMON / "SteamLinuxRuntime_4"
SAVE_REL = Path("pfx/drive_c/users/steamuser/Documents/My Games/NieR_Automata")
SAVES = STEAM / "steamapps/compatdata/524220" / SAVE_REL
EXE_SHA256 = "09854c2d45d9a72e66357e72f50cee379bb2eafe35b3d64e5e88f4eddc8613fa"
PROTECTED = (EXE, SAVES, LIVE / "build/nvr.so", LIVE / "bridge/bin/d3d11.dll",
             LIVE / "bridge/bin/dxgi.dll")
ACTIVE_SESSION = STATE_ROOT / "sessions/active.json"
TARGET = (2560, 1440)
# Calibrated first-slot sequence from the private lab, relative delays in seconds.
LOAD_SLOT = (("Return", 3.4), ("Return", 1.45), ("Return", 1.1),
             ("Left", .35), ("Return", 2.4), ("Return", 1.0))


class IntegrityGuard:
    def __init__(self, paths=None):
        self.paths = tuple(map(Path, PROTECTED if paths is None else paths))
        self.before = None

    def snapshot(self):
        result = {}
        for root in self.paths:
            if root.is_symlink():
                raise RuntimeError(f"Redirected protected path {root}")
            paths = sorted(root.rglob("*")) if root.is_dir() else [root]
            for path in paths:
                if path.is_dir() and not path.is_symlink():
                    continue
                if path.is_symlink() or not path.is_file():
                    raise RuntimeError(f"Missing or unsafe protected file {path}")
                stat = path.stat()
                with path.open("rb") as stream:
                    digest = hashlib.file_digest(stream, "sha256").hexdigest()
                result[str(path)] = dict(sha256=digest, mtime_ns=stat.st_mtime_ns,
                                         size=stat.st_size)
        self.before = result
        return result

    def verify(self, before=None):
        expected = self.before if before is None else before
        if expected is None:
            raise RuntimeError("Integrity snapshot missing")
        after = IntegrityGuard(self.paths).snapshot()
        changed = sorted(k for k in expected.keys() | after.keys() if expected.get(k) != after.get(k))
        if changed:
            raise RuntimeError(f"PROTECTED FILES CHANGED: {changed}")
        return after

    def __enter__(self):
        self.snapshot()
        return self

    def __exit__(self, *exc):
        self.verify()


class AudioSinkGuard:
    """Only unload an owned null sink, even after a PulseAudio server restart."""
    def __init__(self, session_id, *, module_id=None, default_sink=None):
        if not re.fullmatch(r"[a-zA-Z0-9_-]+", session_id):
            raise ValueError("Invalid sink suffix")
        self.name = f"devbench-null_{session_id}"
        self.module_id = module_id
        self.default_sink = default_sink

    @staticmethod
    def _pactl(*args):
        return subprocess.check_output(["pactl", *args], text=True, timeout=10).strip()

    def _sinks(self):
        return {line.split()[1] for line in self._pactl("list", "short", "sinks").splitlines()}

    def start(self):
        self.default_sink = self._pactl("get-default-sink")
        if not self.default_sink or self.name in self._sinks():
            raise RuntimeError("Cannot safely create private audio sink")
        self.module_id = int(self._pactl("load-module", "module-null-sink",
                                         f"sink_name={self.name}",
                                         "sink_properties=device.description=DevBenchNull"))
        try:
            if self.name not in self._sinks() or self.default_sink != self._pactl("get-default-sink"):
                raise RuntimeError("Null sink missing or default sink changed during setup")
        except BaseException:
            self.stop()
            raise
        return self

    def stop(self):
        if self.module_id is None:
            return
        modules = self._pactl("list", "short", "modules").splitlines()
        for line in modules:
            fields = line.split()
            if (fields[:2] == [str(self.module_id), "module-null-sink"]
                    and f"sink_name={self.name}" in fields):
                self._pactl("unload-module", str(self.module_id))
                break
        if self.name in self._sinks():
            raise RuntimeError(f"Failed to remove owned sink {self.name}")
        self.module_id = None
        if self.default_sink != self._pactl("get-default-sink"):
            raise RuntimeError("Default sink changed during DevBench session")

    __enter__ = start

    def __exit__(self, *exc):
        self.stop()


def private_display(ready, host=None):
    """Gamescope writes '<X display> <Wayland display>' to the ready pipe."""
    fields = ready.split()
    display = fields[0] if fields else ""
    if (not re.fullmatch(r":[1-9][0-9]*", display)
            or display == (host or os.environ.get("DISPLAY", "")).split(".")[0]):
        raise RuntimeError(f"Refusing untrusted Gamescope display {display!r}")
    return display


def _scope(sid, role):
    if not re.fullmatch("[0-9a-f]{32}", sid) or role not in ("gs", "game"):
        raise ValueError("Invalid DevBench scope")
    return f"nier-devbench-{sid}-{role}.scope"


def _owned(pid, unit):
    try:
        membership = Path(f"/proc/{int(pid)}/cgroup").read_text()
    except (FileNotFoundError, ProcessLookupError, PermissionError):
        return False
    return any(unit in line.split("/") for line in membership.splitlines())


_X_ERROR_CB = c.CFUNCTYPE(c.c_int, c.c_void_p, c.c_void_p)(lambda _d, _e: 0)


class GameWindow:
    """Bind all input to one Gamescope connection, PID, window and systemd scope."""
    def __init__(self, session):
        self.session = session
        self.wid = None
        self.pid = None
        display = private_display(session["display"])
        self._check_server()
        x = self.x = c.CDLL("libX11.so.6")
        self.xt = c.CDLL("libXtst.so.6")
        x.XSetErrorHandler.argtypes = [c.c_void_p]
        x.XSetErrorHandler.restype = c.c_void_p
        x.XSetErrorHandler(_X_ERROR_CB)
        x.XOpenDisplay.restype = c.c_void_p
        x.XDefaultRootWindow.restype = x.XInternAtom.restype = c.c_ulong
        self.d = c.c_void_p(x.XOpenDisplay(display.encode()))
        if not self.d:
            raise RuntimeError("Cannot open private Gamescope X display")
        self.root = x.XDefaultRootWindow(self.d)

    def close(self):
        self.x.XCloseDisplay(self.d)

    def _check_server(self):
        if not _owned(self.session["gamescope_pid"], _scope(self.session["id"], "gs")):
            raise RuntimeError("Private Gamescope process is gone")

    def _prop(self, window, name):
        atom = self.x.XInternAtom(self.d, name, 1)
        if not atom:
            return None
        typ, count, rest, bits, buf = c.c_ulong(), c.c_ulong(), c.c_ulong(), c.c_int(), c.c_void_p()
        status = self.x.XGetWindowProperty(
            self.d, c.c_ulong(window), c.c_ulong(atom), 0, 128, 0, 0,
            c.byref(typ), c.byref(bits), c.byref(count), c.byref(rest), c.byref(buf))
        try:
            if status or not buf or not count.value:
                return None
            if bits.value == 32:
                return c.cast(buf, c.POINTER(c.c_ulong))[0]
            if bits.value == 8:
                return c.string_at(buf, count.value)
        finally:
            if buf:
                self.x.XFree(buf)

    def _focused(self):
        self._check_server()
        wid = self._prop(self.root, b"_NET_ACTIVE_WINDOW")
        if not wid:
            return False
        focus, revert = c.c_ulong(), c.c_int()
        self.x.XGetInputFocus(self.d, c.byref(focus), c.byref(revert))
        pid = self._prop(wid, b"_NET_WM_PID")
        classes = self._prop(wid, b"WM_CLASS") or b""
        if (focus.value != wid or not pid or b"steam_app_524220" not in classes.split(b"\0")
                or not _owned(pid, _scope(self.session["id"], "game"))):
            return False
        if self.wid is None:
            self.wid, self.pid = wid, pid
        return (wid, pid) == (self.wid, self.pid)

    def geometry(self):
        if not self._focused():
            return None
        params = [c.c_ulong(), c.c_int(), c.c_int(), *(c.c_uint() for _ in range(4))]
        if self.x.XGetGeometry(self.d, c.c_ulong(self.wid), *(c.byref(p) for p in params)):
            return params[3].value, params[4].value

    def tap(self, key):
        code = self.x.XKeysymToKeycode(self.d, self.x.XStringToKeysym(key.encode()))
        if not code:
            raise ValueError(key)
        for down in (1, 0):
            self.x.XGrabServer(self.d)
            try:
                if not self._focused():
                    raise RuntimeError("Private game window lost focus. Input cancelled.")
                if not self.xt.XTestFakeKeyEvent(self.d, code, down, 0):
                    raise RuntimeError("XTest input failed")
            finally:
                self.x.XUngrabServer(self.d)
                self.x.XSync(self.d, 0)
            if down:
                time.sleep(.09)
        time.sleep(.16)


def _prefix_saves():
    dest = STATE_ROOT / "prefix" / SAVE_REL
    if dest.resolve() != dest:
        raise RuntimeError(f"Refusing redirected prefix save directory {dest}")
    return dest


def _discard_saves():
    dest = _prefix_saves()
    if dest.exists():
        shutil.rmtree(dest)


def _prepare_prefix(high):
    prefix = STATE_ROOT / "prefix"
    if not prefix.exists():
        with tempfile.TemporaryDirectory(dir=STATE_ROOT, prefix=".seed-") as tmp:
            seed = Path(tmp) / "prefix"
            subprocess.run(["cp", "-a", "--reflink=auto", "--", LAB / "compat", seed],
                           check=True)
            seed.rename(prefix)
    if not (prefix / "pfx/drive_c").is_dir():
        raise RuntimeError("Incomplete DevBench Proton prefix")
    _discard_saves()
    dest = _prefix_saves()
    if any(p.is_symlink() for p in SAVES.rglob("*")):
        raise RuntimeError("Refusing symlinks in game saves")
    shutil.copytree(SAVES, dest)
    if high:
        # Graphic.ini contains the display identity. Resolution, fullscreen and
        # MSAA are in the lab's calibrated companion settings files.
        for name in ("Graphic.ini", "SystemData.dat", "GameData.dat"):
            shutil.copy2(LAB / "opts/high" / name, dest / name)


def resolve_build(build):
    if str(build) == "stock":
        return None
    if str(build) == "live-v31":
        return LIVE
    path = Path(build).expanduser()
    if not path.is_absolute():
        path = STATE_ROOT / "builds" / path
    if path.resolve() != path or not path.is_dir() or not (path / "run.sh").is_file():
        raise ValueError(f"Invalid staged NVR build {build}")
    return path


def _clean_env(env):
    return {k: v for k, v in env.items()
            if not k.startswith(("VK_", "NIER_", "NVR_", "DEVBENCH_", "DXVK_", "WINE",
                                 "PROTON_", "STEAM_COMPAT_", "PRESSURE_VESSEL_"))
            and k not in {"DISPLAY", "WAYLAND_DISPLAY", "WAYLAND_SOCKET", "LD_PRELOAD",
                          "GAMESCOPE_WAYLAND_DISPLAY", "SDL_VIDEODRIVER", "XAUTHORITY"}}


def gamescope_command(fd):
    env = _clean_env(tool_env())
    program = shutil.which("gamescope", path=env["PATH"])
    if not program:
        raise FileNotFoundError("gamescope missing from system PATH and DevBench sysroot")
    return [program, "--backend", "headless", "-W", "2560", "-H", "1440",
            "-w", "2560", "-h", "1440", "-r", "144", "--force-windows-fullscreen",
            "--expose-wayland", "-R", str(fd)], env


def game_command(session, *, profiler=True, vvl=False, syncval=False, highfps=False,
                 proxy=None, options=None):
    """Pure argument/environment construction. Launch wrappers always live in the session."""
    work = Path(session["work_dir"])
    stock = session["build"] == "stock"
    env = _clean_env(os.environ)
    env.update(DISPLAY=private_display(session["display"]), XDG_SESSION_TYPE="x11",
               SDL_VIDEODRIVER="x11", SteamAppId="524220", SteamGameId="524220",
               STEAM_COMPAT_APP_ID="524220", STEAM_COMPAT_CLIENT_INSTALL_PATH=str(STEAM),
               STEAM_COMPAT_DATA_PATH=str(STATE_ROOT / "prefix"),
               STEAM_COMPAT_INSTALL_PATH=str(work), STEAM_COMPAT_LIBRARY_PATHS=str(STEAM / "steamapps"),
               STEAM_COMPAT_TOOL_PATHS=f"{PROTON}:{RUNTIME}",
               PRESSURE_VESSEL_FILESYSTEMS_RW=str(STATE_ROOT),
               PRESSURE_VESSEL_FILESYSTEMS_RO=f"{GAME}:{LAB}:{LAYERS}:{SAVES.parent}",
               PRESSURE_VESSEL_VARIABLE_DIR=str(STATE_ROOT / "cache/vessel"),
               PROTON_LOG="1", PROTON_LOG_DIR=session["log_dir"], WINEDEBUG="-all",
               PULSE_SINK=session["sink"], PULSE_PROP="application.name=DevBench media.role=game",
               DXVK_STATE_CACHE_PATH=str(STATE_ROOT / "cache/dxvk"),
               DXVK_SHADER_CACHE_PATH=str(STATE_ROOT / "cache/dxvk"),
               DXVK_LOG_PATH=session["log_dir"], __GL_SHADER_DISK_CACHE="1",
               __GL_SHADER_DISK_CACHE_PATH=str(STATE_ROOT / "cache/nvidia"),
               XDG_CACHE_HOME=str(STATE_ROOT / "cache"), PYTHONDONTWRITEBYTECODE="1")
    layers, paths = [], []
    if profiler:
        layers.append("VK_LAYER_LOCAL_nier_devbench")
        paths.append(str(LAYERS))
        env["DEVBENCH_PROF_DIR"] = session["prof_dir"]
        if session.get("capture"):
            env["DEVBENCH_CAPTURE_ENABLE"] = "1"
    if vvl or syncval:
        layers.append("VK_LAYER_KHRONOS_validation")
        paths.append(str(LAB / "validate/vvl"))
    if syncval:
        env["VK_LAYER_ENABLES"] = "VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT"
        env["VK_KHRONOS_VALIDATION_VALIDATE_SYNC"] = "true"
    if layers:
        env.update(VK_ADD_LAYER_PATH=":".join(paths), VK_INSTANCE_LAYERS=":".join(layers))
    overrides = []
    cmd = [str(RUNTIME / "run"), "--", str(PROTON / "proton"), "run", str(work / EXE.name)]
    if proxy:
        name = Path(proxy).name
        if not re.fullmatch(r"[a-zA-Z0-9_]+\.dll", name, re.I) or Path(name).stem.lower() in {
                "steam_api64", "dinput8", "d3d11", "dxgi"}:
            raise ValueError(f"Conflicting or invalid proxy DLL {name}")
        overrides.append(f"{Path(name).stem}=n,b")
        env.update(WINEPATH=f"Z:{work}", PATH=f"{work}:{env['PATH']}",
                   DEVBENCH_IPC_PORT=str(session["ipc_port"]),
                   DEVBENCH_CTRL_LOG=f"Z:{Path(session['log_dir']) / 'companion.log'}")
        if not stock:
            # The companion verifies the original Steam PE image. The optional
            # FSR menu would edit that image in the bridge's temporary directory.
            env["NIER_FSR_MENU"] = "0"
            # bridge/run.sh changes cwd into its own .run.*. Install the same proxy
            # there *after* NVR's local-mod guard and before entering the runtime.
            cmd = ["bash", "-ec", 'cp -- "$1" ./; shift; exec "$@"', "devbench",
                   str(work / name), *cmd]
    if not stock:
        for key, value in (options or {}).items():
            if not re.fullmatch(r"NIER_[A-Z0-9_]+", key):
                raise ValueError(f"Invalid renderer option {key}")
            env[key] = str(value)
        env["NIER_FPS"] = "unlimited" if highfps else "stock"
        cmd.insert(0, str(work.parent / "nvr/run.sh"))
    elif highfps:
        overrides.append("dinput8=n,b")
        env.update(DXVK_FRAME_RATE="0", DXVK_CONFIG="dxgi.syncInterval = 0; dxgi.maxFrameRate = 0")
    if overrides:
        env["WINEDLLOVERRIDES"] = ";".join(overrides)
    return cmd, env


def _latest_frame(prof_dir):
    """Read the last complete row only. Present logs can grow to millions of rows."""
    files = list(Path(prof_dir).glob("frames-*.csv"))
    if not files:
        return None
    path = max(files, key=lambda p: p.stat().st_mtime_ns)
    with path.open("rb") as stream:
        headers = stream.readline().decode().strip().split(",")
        stream.seek(max(stream.tell(), path.stat().st_size - 4096))
        rows = stream.read().split(b"\n")[:-1]
    if not rows:
        return None
    row = dict(zip(headers, rows[-1].decode().strip().split(",")))
    return (int(row["mono_ns"]), int(row.get("swap_w", row.get("width", 0))),
            int(row.get("swap_h", row.get("height", 0))))


def bootstrap(session, *, profiler=True, companion=False, timeout=120, title_delay=6):
    """Wait for a progressing 1440p window and navigate deterministically into gameplay."""
    deadline = time.monotonic() + timeout
    if companion:
        from .ipc import CompanionClient
        client = CompanionClient(session["ipc_port"], timeout_s=1)
    with closing(GameWindow(session)) as window:
        stable_since = sent_at = wrong_since = previous = None
        last_action = 0.0
        state4_tries = 0
        progress = time.monotonic()
        while time.monotonic() < deadline:
            now = time.monotonic()
            size = window.geometry()
            frame = _latest_frame(session["prof_dir"]) if profiler else None
            if frame and all(frame[1:]):
                size = frame[1:] if size else None
            if frame and frame[0] != previous:
                previous, progress = frame[0], now
            if profiler and previous and now - progress > 15:
                raise TimeoutError("Frozen swapchain")
            if size == (1600, 900):
                wrong_since = wrong_since or now
                if now - wrong_since > 18:
                    raise TimeoutError("Stalled at the 1600x900 startup swapchain")
            else:
                wrong_since = None
            if size != TARGET or (profiler and frame is None):
                stable_since = None
            else:
                stable_since = stable_since or now
                session.update(pid=window.pid, window_id=window.wid)
                if companion:
                    try:
                        state = client.state()
                    except OSError:
                        state = {}
                    if state.get("in_gameplay") and not state.get("is_loading") and not state.get("is_fading"):
                        client.wait_ready(timeout_s=10, settle_frames=10)
                        session["gameplay_verified"] = True
                        return
                    if state.get("in_title") and now - last_action >= 1.2:
                        ts = state.get("title_state")
                        if ts == 4:
                            if state4_tries == 0:
                                window.tap("Return")
                                time.sleep(0.9)
                            window.tap("Left")
                            time.sleep(0.3)
                            window.tap("Return")
                            state4_tries += 1
                            last_action = time.monotonic()
                        elif ts in (2, 3, 7):
                            window.tap("Return")
                            last_action = time.monotonic()
                        elif now - stable_since >= title_delay and now - last_action >= 2.5:
                            window.tap("Return")
                            last_action = time.monotonic()
                    elif not state.get("in_title") and sent_at is None and now - stable_since >= title_delay:
                        for key, delay in LOAD_SLOT:
                            window.tap(key)
                            time.sleep(delay)
                        sent_at = time.monotonic()
                else:
                    if sent_at is None and now - stable_since >= title_delay:
                        for key, delay in LOAD_SLOT:
                            window.tap(key)
                            time.sleep(delay)
                        sent_at = time.monotonic()
                    elif sent_at is not None and now - sent_at > 12:
                        session["gameplay_verified"] = False
                        return
            time.sleep(.25)
    raise TimeoutError("Timed out waiting for focused 1440p gameplay")


def load_active_session():
    try:
        session = json.loads(ACTIVE_SESSION.read_text())
    except FileNotFoundError:
        return None
    _scope(session["id"], "gs")  # validate ID before using it for cleanup
    return session


@contextmanager
def _session_lock():
    sessions = state_dir("sessions")
    with (sessions / ".lock").open("a+b") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield


def _save(session):
    with tempfile.NamedTemporaryFile("w", dir=ACTIVE_SESSION.parent, delete=False) as tmp:
        json.dump(session, tmp, indent=2)
    os.replace(tmp.name, ACTIVE_SESSION)


def _members(unit):
    return [int(path.name) for path in Path("/proc").glob("[0-9]*") if _owned(path.name, unit)]


def _stop_scope(unit):
    # Wine children can call setsid(). The transient scope includes those too.
    if not _members(unit):
        return
    subprocess.run(["systemctl", "--user", "stop", unit], check=False, timeout=20)
    remaining = _members(unit)
    if remaining:
        raise RuntimeError(f"Processes still in {unit}: {remaining}")


def ensure_steam(timeout=25):
    """Ensure a Steam client is running so Proton Steamworks IPC succeeds."""
    if subprocess.run(["pgrep", "-x", "steam"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0:
        return
    steam_dir = state_dir("steam")
    log = steam_dir / "steam.log"
    cmd = [
        "systemd-run", "--user", "--scope", "--quiet", "--collect",
        "--unit=nier-devbench-steam.scope", "--",
        "bash", "-c",
        f'Xvfb :99 -screen 0 1280x720x24 >/dev/null 2>&1 & XVPID=$!; sleep 0.5; '
        f'trap "kill $XVPID 2>/dev/null || true" EXIT; '
        f'DISPLAY=:99 WAYLAND_DISPLAY= SDL_VIDEODRIVER=x11 '
        f'exec steam -silent -no-browser -nofriendsui -cef-disable-gpu -noverifyfiles >"{log}" 2>&1',
    ]
    subprocess.Popen(cmd, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
    deadline = time.monotonic() + timeout
    seen_at = None
    while time.monotonic() < deadline:
        if subprocess.run(["pgrep", "-x", "steam"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL).returncode == 0:
            seen_at = seen_at or time.monotonic()
            if time.monotonic() - seen_at >= 6.0:
                return
        time.sleep(0.5)
    raise TimeoutError("Headless Steam client did not become ready")


class SessionManager:
    load_active_session = staticmethod(load_active_session)

    def __init__(self):
        self._children = {}

    def _spawn(self, session, role, cmd, env, pass_fds=()):
        unit = _scope(session["id"], role)
        argv = ["systemd-run", "--user", "--scope", "--quiet", "--collect",
                "--property=TimeoutStopSec=5s", f"--unit={unit}", "--", *cmd]
        with (Path(session["log_dir"]) / f"{role}.log").open("ab") as log:
            proc = subprocess.Popen(argv, cwd=session["work_dir"], env=env, stdin=subprocess.DEVNULL,
                                    stdout=log, stderr=subprocess.STDOUT, pass_fds=pass_fds,
                                    start_new_session=True)
        self._children[role] = proc
        deadline = time.monotonic() + 10
        while not _owned(proc.pid, unit):
            if proc.poll() is not None:
                raise RuntimeError(f"{unit} exited. Check {log.name}")
            if time.monotonic() >= deadline:
                raise TimeoutError(f"Scope did not start: {unit}")
            time.sleep(.05)
        return proc.pid

    def _gamescope(self, session):
        read_fd, write_fd = os.pipe()
        gs_log = Path(session["log_dir"]) / "gs.log"
        x11 = c.CDLL("libX11.so.6")
        x11.XOpenDisplay.restype = c.c_void_p
        with os.fdopen(read_fd, "rb") as reader:
            with os.fdopen(write_fd, "wb"):
                cmd, env = gamescope_command(write_fd)
                env["PULSE_SINK"] = session["sink"]
                env["XDG_CACHE_HOME"] = str(STATE_ROOT / "cache")
                session["gamescope_pid"] = self._spawn(session, "gs", cmd, env, (write_fd,))
            deadline = time.monotonic() + 25
            display = None
            while time.monotonic() < deadline:
                if select.select([reader], [], [], 0.2)[0]:
                    raw = os.read(read_fd, 1024).decode(errors="replace").strip()
                    if raw:
                        display = private_display(raw)
                        break
                if gs_log.is_file():
                    text = gs_log.read_text(errors="replace")
                    matches = re.findall(r"Starting Xwayland on (:[1-9][0-9]*)", text)
                    if matches and "vblank:" in text:
                        cand = private_display(matches[-1])
                        d = x11.XOpenDisplay(cand.encode())
                        if d:
                            x11.XCloseDisplay(c.c_void_p(d))
                            display = cand
                            break
            if not display:
                raise TimeoutError("Gamescope ready-fd timed out")
            session["display"] = display
        _save(session)

    def status(self):
        session = load_active_session()
        if not session:
            return {"active": False}
        alive = all(session.get(key) and _owned(session[key], _scope(session["id"], role))
                    for key, role in (("gamescope_pid", "gs"), ("pid", "game")))
        return dict(session, active=alive)

    def start(self, build="live-v31", *, profile=True, capture=False, vvl=False, syncval=None,
              highfps=None, high=True, companion=None, ipc_port=17920, options=None,
              bootstrap_game=True, retries=1, title_delay=12):
        """Start one session. None auto-detects the companion. False disables it."""
        if not 1 <= ipc_port <= 65535 or retries < 0:
            raise ValueError("Invalid IPC port or retry count")
        source = resolve_build(build)
        if highfps is None:
            highfps = source is not None
        if companion is None:
            dirs = ("companion", "companion/build", "companion/bin", "build/companion", "build")
            candidates = (PROJECT / folder / "xinput1_4.dll" for folder in dirs)
            companion = os.environ.get("DEVBENCH_COMPANION_DLL") or next(
                (p for p in candidates if p.is_file()), None)
        proxy = Path(companion).resolve(strict=True) if companion else None
        profiler = profile or capture
        if profiler and not all((LAYERS / f"devbench_prof.{ext}").is_file() for ext in ("so", "json")):
            raise FileNotFoundError("Build the DevBench profiler with layers/build.sh first")
        with _session_lock():
            if load_active_session() is not None:
                raise RuntimeError("An active or interrupted session already owns the prefix. Stop it first.")
            for attempt in range(retries + 1):
                sid = uuid4().hex
                root = state_dir("sessions", sid)
                work = root / "game"
                work.mkdir()
                log = state_dir("runs", sid, "logs")
                prof = state_dir("runs", sid, "prof")
                audio = AudioSinkGuard(sid)
                session = dict(id=sid, build=str(build), work_dir=str(work), log_dir=str(log),
                               prof_dir=str(prof), ipc_port=ipc_port, sink=audio.name,
                               highfps=highfps, profile=profiler, capture=capture,
                               companion=str(proxy) if proxy else None, vvl=vvl or bool(syncval),
                               pid=None, gamescope_pid=None, display=None, sink_module_id=None)
                try:
                    session["integrity"] = IntegrityGuard().snapshot()
                    if session["integrity"][str(EXE)]["sha256"] != EXE_SHA256:
                        raise RuntimeError("Unsupported Steam executable")
                    _save(session)
                    for name in ("dxvk", "nvidia", "vessel"):
                        state_dir("cache", name)
                    _prepare_prefix(high)
                    session["prefix_ready"] = True
                    _save(session)
                    subprocess.run(["cp", "--reflink=auto", "--", EXE, work / EXE.name], check=True)
                    for name in ("data", "steam_api64.dll"):
                        (work / name).symlink_to(GAME / name)
                    if source:
                        copy_runtime(source, root / "nvr")
                    elif highfps:
                        for name in FPS_FILES:
                            shutil.copy2(LIVE / name, work)
                    audio.start()
                    session.update(sink_module_id=audio.module_id, default_sink=audio.default_sink)
                    _save(session)
                    ensure_steam()
                    self._gamescope(session)
                    cmd, env = game_command(session, profiler=profiler, vvl=vvl,
                                            syncval=vvl if syncval is None else syncval,
                                            highfps=highfps, proxy=proxy, options=options)
                    if proxy:
                        shutil.copy2(proxy, work / proxy.name)
                    session["launcher_pid"] = session["pid"] = self._spawn(session, "game", cmd, env)
                    _save(session)
                    if bootstrap_game:
                        bootstrap(session, profiler=profiler, companion=bool(proxy), title_delay=title_delay)
                    _save(session)
                    return session
                except BaseException as exc:
                    self._cleanup(session)
                    if not isinstance(exc, TimeoutError) or attempt == retries:
                        raise

    def _cleanup(self, session):
        sid = session["id"]
        root = STATE_ROOT / "sessions" / sid
        errors = []
        for role in ("game", "gs"):
            try:
                child = self._children.pop(role, None)
                if child and child.poll() is None and not _owned(child.pid, _scope(sid, role)):
                    # Startup may have failed before systemd created the scope.
                    child.kill()
                _stop_scope(_scope(sid, role))
                if child:
                    child.wait(timeout=5)
            except Exception as exc:
                errors.append(exc)
        try:
            AudioSinkGuard(sid, module_id=session.get("sink_module_id"),
                           default_sink=session.get("default_sink")).stop()
        except Exception as exc:
            errors.append(exc)
        if not errors:
            try:
                if session.get("prefix_ready"):
                    _discard_saves()
                if root.resolve() != root:
                    raise RuntimeError("Unsafe session cleanup path")
                if root.exists():
                    shutil.rmtree(root)
                ACTIVE_SESSION.unlink(missing_ok=True)
            except Exception as exc:
                errors.append(exc)
        if session.get("integrity"):
            IntegrityGuard().verify(session["integrity"])
        if errors:
            raise RuntimeError(f"Session cleanup incomplete: {errors}")

    def stop(self):
        with _session_lock():
            session = load_active_session()
            if session:
                self._cleanup(session)
            return {"active": False, "stopped": session["id"] if session else None}
