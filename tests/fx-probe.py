"""Private helper for fx-smoke.sh. Only the guest sends X input."""
import csv
import ctypes
import json
import os
from pathlib import Path
import re
import shutil
import subprocess as sp
import sys
import time

SHARE = Path("/home/steamos/MacShare")
PROF = Path("prof")
CLI = "db/bin/devbench" if sys.platform == "linux" else "bin/devbench"
os.environ["DEVBENCH_IPC_PORT"] = "17920"


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def db(*args, quiet=False):
    result = sp.run([CLI, *args], text=True, capture_output=True, timeout=90)
    require(result.returncode == 0, f"{args} failed: {result.stderr[:300]}")
    receipt = re.search(r"^DevBench evidence ([0-9a-f]{64})$", result.stderr, re.M)
    require(receipt, f"No receipt for {args}")
    record = json.loads(sp.check_output(
        [CLI, "verify", receipt[1], "--command", args[0]], timeout=30))
    require(record["exit_code"] == 0 and record["argv"] == list(args), "Wrong receipt")
    if not quiet:
        print(*args, "verified", receipt[1])
    if args[:2] == ("analyze", "capture"):
        return
    return json.loads(result.stdout)


def wait_for(description, check, seconds=45):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if check():
            return
        sp.run(["systemctl", "--user", "is-active", "--quiet", "fx-smoke"], check=True)
        time.sleep(.25)
    raise RuntimeError(f"Timed out waiting for {description}")


def xprop(display, *args):
    return sp.check_output(["xprop", "-display", display, *args], text=True).strip()


def load_slot(pid):
    # Limit XTest to our game on the secondary Xwayland display.
    tree = sp.check_output(["xwininfo", "-display", ":1", "-root", "-tree"], text=True)
    windows = re.findall(r'(0x[0-9a-f]+) "NieR:Automata".*"steam_app_524220"', tree)
    require(len(windows) == 1, "Expected one NieR window")
    window = windows[0]
    owner = f"_NET_WM_PID(CARDINAL) = {pid}"
    require(xprop(":1", "-id", window, "_NET_WM_PID") == owner, "Wrong game owner")
    xprop(":1", "-id", window, "-f", "STEAM_GAME", "32c", "-set", "STEAM_GAME", "524220")
    xprop(":0", "-root", "-f", "GAMESCOPECTRL_BASELAYER_APPID", "32c",
          "-set", "GAMESCOPECTRL_BASELAYER_APPID", "524220")
    focused = "GAMESCOPE_FOCUSED_APP(CARDINAL) = 524220"
    wait_for("game focus", lambda: xprop(":0", "-root", "GAMESCOPE_FOCUSED_APP") == focused, 10)
    x = ctypes.CDLL("libX11.so.6")
    xt = ctypes.CDLL("libXtst.so.6")
    x.XOpenDisplay.restype = ctypes.c_void_p
    x.XStringToKeysym.restype = ctypes.c_ulong
    display = ctypes.c_void_p(x.XOpenDisplay(b":1"))
    require(display.value, "No game display")

    x.XSetInputFocus(display, int(window, 16), 2, 0)
    x.XSync(display, 0)

    def tap(key, delay):
        require(xprop(":1", "-id", window, "_NET_WM_PID") == owner, "Lost game window")
        code = x.XKeysymToKeycode(display, x.XStringToKeysym(key))
        for down in (1, 0):
            focus, revert = ctypes.c_ulong(), ctypes.c_int()
            x.XGrabServer(display)
            try:
                x.XGetInputFocus(display, ctypes.byref(focus), ctypes.byref(revert))
                require(focus.value == int(window, 16), "Lost X focus")
                require(xt.XTestFakeKeyEvent(display, code, down, 0), "XTest failed")
            finally:
                x.XUngrabServer(display)
                x.XSync(display, 0)
            time.sleep(.12)
        time.sleep(delay)

    # State 2 includes the fade. Step 6 is the interactive prompt.
    for state, step, delay in [(2, 6, 2.5), (3, 2, 1.5), (4, 1, 1)]:
        def ready():
            snapshot = db("state", quiet=True)
            return (snapshot["title_state"], snapshot["title_step"]) == (state, step)

        wait_for(f"title {state}/{step}", ready, 12)
        print("title", state, step)
        time.sleep(.5)
        tap(b"Return", delay)
        # The first key can be consumed when Gamescope hands over focus.
        if state == 2:
            for _ in range(3):
                if not ready():
                    break
                tap(b"Return", delay)
    tap(b"Left", .35)
    tap(b"Return", 2.4)
    wait_for("load confirmation", lambda: db("state", quiet=True)["title_state"] == 7, 10)
    tap(b"Return", 1)
    x.XCloseDisplay(display)
    wait_for("slot 0 gameplay", lambda: db("state", quiet=True)["in_gameplay"], 90)


def guest():
    log = Path("companion.log")
    wait_for("companion", lambda: log.exists() and "listening on 127.0.0.1:17920" in log.read_text())
    wait_for("title", lambda: db("state", quiet=True)["title_state"] == 2, 70)
    state = db("state")
    require(state["hooks_installed"] and state["tick_count"] and state["camera_commits"], "Inactive hooks")
    frames, = PROF.glob("frames-*.csv")
    pid = int(frames.stem.split("-")[1])
    maps = Path(f"/proc/{pid}/maps").read_text()
    for module in ("libarm64ecfex.so", "libvulkan_virtio.so", "devbench_prof.so", "/game/xinput1_4.dll"):
        require(module in maps, f"Missing {module}")
    # reserve_near first tries the next 64 KiB boundary past the stock image.
    base = int(next(line.split("-")[0] for line in maps.splitlines()
                    if line.endswith("/game/NieRAutomata.exe")), 16)
    page = (base + 0x018be000 + 65535) & ~65535
    require(f"{page:x}-{page + 4096:x} r-xp " in maps, "Expected RX trampoline mapping")
    print("RX trampoline candidate", hex(page))
    load_slot(pid)
    state = db("warp", "flooded_city")
    require(state["in_gameplay"] and state["subphase"] == "80_30_AB_Submerge_City", "Warp failed")
    require(db("camera", "lock")["locked"], "Camera did not lock")
    require(db("camera", "motion", "still")["motion"] == "still", "Camera did not hold")
    print("C guest", state["subphase"], "ticks", state["tick_count"], "commits", state["camera_commits"])

    def request(name, contents, marker):
        tmp = PROF / "pending"
        tmp.write_text(contents + "\n")
        tmp.rename(PROF / name)
        wait_for(marker, lambda: (PROF / marker).is_file())

    request("request", "profile pass 4", "pass.done")
    request("capture", str((PROF / "frame.ppm").resolve()), "frame.ppm.done")
    db("analyze", "capture", "prof/frame.ppm", "--out", "prof/frame.png")
    request("request", "profile_draws draws 24", "draws.done")
    # Wait for the profiler's buffered frame CSV to include the last present.
    meta = json.loads((PROF / "draws.meta.json").read_text())
    end = meta["first_frame"] + meta["frames"] - 1
    wait_for("frame log", lambda: int(frames.read_text().splitlines()[-1].split(",")[0]) >= end)
    shutil.copytree(PROF, SHARE / "result")
    require(db("state")["tick_count"] > state["tick_count"], "Stalled after burst")


def host(out):
    require(db("state")["in_gameplay"], "No gameplay on SSH tunnel")
    require(db("camera", "motion", "orbit360", "--duration", "6")["motion"] == "orbit360", "Orbit failed")
    a = db("camera", "get")
    time.sleep(.5)
    b = db("camera", "get")
    require(a["eye"] != b["eye"] and a["target"] == b["target"], "No camera orbit")
    tail = db("analyze", "tail", str(out), "0", "9223372036854775807")
    print("Present log", tail["count"], "rows")
    for tag, count in (("pass", 4), ("draws", 24)):
        data = db("analyze", "profile", str(out / f"{tag}.done"))
        (out / f"{tag}.json").write_text(json.dumps(data))
        meta = data["meta"]
        require(tail["last_frame"] >= meta["first_frame"] + count - 1, "Short frame log")
        require(data["valid"] and data["zero_residual_ticks"] and meta["queries"] > 0
                and meta["frames"] == count and meta["profile_draws"] == (tag == "draws")
                and not (meta["result"] or meta["missing"] or meta["skipped"]), f"Incomplete {tag}")
        with (out / f"{tag}.events.csv").open() as f:
            renders = [r for r in csv.DictReader(f) if r["op"] == "render"]
        require(renders and all(r["available"] == "1" and int(r["end_tick"]) >= int(r["start_tick"])
                                for r in renders), "Unclosed render timestamps")
        print(tag, meta, "closed render events", len(renders))
    diff = db("diff", str(out / "frame.ppm"), str(out / "frame.png"), "--metrics-only",
              "--label-a", "PPM", "--label-b", "PNG", "--out", str(out / "diff"))
    require(diff["resolution_ok"] and diff["max_delta"] == 0, "Lossy or unexpected readback")
    print("D verified", diff["width"], diff["height"], "max delta", diff["max_delta"])


if __name__ == "__main__":
    if sys.argv[1:] == ["guest"] and sys.platform == "linux" and Path.cwd().name.startswith("fx-smoke."):
        guest()
    elif sys.platform == "darwin" and len(sys.argv) == 3 and sys.argv[1] == "host":
        host(Path(sys.argv[2]))
    else:
        sys.exit("Run tests/fx-smoke.sh --clone-only")
