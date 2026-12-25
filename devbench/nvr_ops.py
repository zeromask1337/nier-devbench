"""Reproducible, out-of-tree NVR builds. Never run wrappers in a source install."""
from contextlib import contextmanager
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from .gpu_guard import bench_lock, lock_path

HOME = Path("/home/flippy")
STATE_ROOT = HOME / ".local/state/nier-devbench"
LAB = HOME / ".cache/na-render.r0A5gU24"
ARCHIVE = HOME / ".t3/scratch/2026-12-14-since-release-nier-automata-steam-5f884ed3"
ROUTES = ("nvr22/results/pacing/v197Steer_01", "nvr2/results/v193Bmove")
DEV = LAB / "dev/usr"
LIVE = HOME / ".local/share/nier-vulkan-2.1"
STEAM = HOME / ".local/share/Steam"
GAME = STEAM / "steamapps/common/NieRAutomata"
EXE = GAME / "NieRAutomata.exe"
RUNTIME_FILES = (
    "run.sh", "build/nvr.so", "build/nvr.json", "bridge/run.sh",
    "bridge/setup-highfps.sh", "bridge/menu.py", "bridge/english.py",
    "bridge/bin/d3d11.dll", "bridge/bin/dxgi.dll", "bridge/bin/screen.bin",
    "bridge/shading/run.sh", "bridge/shading/build/nier.so",
    "bridge/shading/build/nier.json",
)
FPS_FILES = ("bridge/deps/dinput8.dll", "bridge/deps/AutomataHighFPS.ini")


def state_dir(*parts):
    path = STATE_ROOT.joinpath(*parts)
    if ".." in path.parts or path.resolve() != path or not path.is_relative_to(STATE_ROOT):
        raise ValueError(f"Unsafe DevBench state directory {path}")
    path.mkdir(mode=0o700, parents=True, exist_ok=True)
    return path


def tool_env():
    env = os.environ.copy()
    for key, path in (("PATH", DEV / "bin"), ("LD_LIBRARY_PATH", DEV / "lib"),
                      ("XDG_DATA_DIRS", DEV / "share"),
                      ("PYTHONPATH", DEV / "lib" / f"python{sys.version_info.major}.{sys.version_info.minor}" / "site-packages")):
        previous = env.get(key) or ("/usr/local/share:/usr/share" if key == "XDG_DATA_DIRS" else "")
        env[key] = os.pathsep.join(filter(None, (str(path), previous)))
    env["PYTHONDONTWRITEBYTECODE"] = "1"
    return env


def validate_stage_name(name):
    if not isinstance(name, str) or not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9._-]{0,95}", name):
        raise ValueError("Expected a single, non-hidden NVR stage name")
    if name in {"live-v31", "stock"}:
        raise ValueError("Reserved build name")
    return name


def validate_source(src_dir):
    src = Path(src_dir).expanduser().resolve(strict=True)
    if any(src.is_relative_to(root) for root in (GAME, STEAM, LIVE, LAB, STATE_ROOT / "builds")):
        raise ValueError(f"Expected NVR source checkout, got {src}")
    for name in ("build.sh", "bridge/build-layer.sh", "bridge/build.sh", "tests/run.sh", "run.sh"):
        script = src / name
        if not script.is_file() or script.resolve() != script:
            raise ValueError(f"Missing or symlinked NVR script {script}")
    return src


def copy_runtime(source, dest, *, bridge=None, fps=None):
    """Whitelist the runtime. In particular, never share .run.*, deps or menu state."""
    for name in (*RUNTIME_FILES, *FPS_FILES):
        root = source
        if name.startswith("bridge/bin/") and bridge is not None:
            root = bridge
        if name in FPS_FILES:
            root = fps or source
            if not (root / name).is_file():
                root = LIVE
        target = dest / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / name, target)


def scan_leaks(src_dir, limit=8 * 1024**2):
    """Check all staged, unstaged and untracked paths, including spaces/newlines."""
    src = Path(src_dir)
    status = subprocess.check_output(
        ["git", "--no-optional-locks", "status", "--porcelain=v1", "--no-renames",
         "--untracked-files=all", "-z"], cwd=src)
    leaks = []
    for entry in status.split(b"\0"):
        if not entry:
            continue
        name = os.fsdecode(entry[3:])
        path = src / name
        if not path.exists():
            continue
        if (path.suffix.lower() in {".exe", ".dll", ".dat", ".cpk", ".rdc", ".sav", ".vdf",
                                    ".png", ".ppm", ".raw", ".dds", ".mp4", ".mkv", ".bin"}
                or path.name.lower() == "graphic.ini" or path.stat().st_size > limit):
            leaks.append(name)
    if leaks:
        raise RuntimeError(f"Unexpected game/build artifacts in git status: {leaks}")


@contextmanager
def _workspace(src):
    # tests/run.sh compares against build/ and bridge/shading/build/. Give it a
    # fresh copy, even when the input is the read-only reference checkout.
    cache = state_dir("cache")
    env = tool_env()
    for key in list(env):
        if key.startswith(("NVR_TEST_", "VK_", "NIER_")) or key in {
                "BUILD_DIR", "NVR_LAB", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "CPATH"}:
            del env[key]
    env.update(NVR_BENCH_LOCK=str(lock_path()), CACHE_DIR=str(state_dir("cache", "dxvk-archives")))
    with bench_lock(build=True), tempfile.TemporaryDirectory(dir=cache, prefix="source-") as temp:
        work = Path(temp) / "nvr"
        env["TMPDIR"] = temp
        shutil.copytree(src, work, symlinks=True,
                        ignore=shutil.ignore_patterns(".git", "build", "rebuilt", "bin", "deps",
                                                     ".run.*", "__pycache__", "results"))
        if any(path.is_symlink() for path in work.rglob("*")):
            raise ValueError("NVR source must be self-contained (no symlinks)")
        if (DEV / "include/vulkan").is_dir():
            env["CPLUS_INCLUDE_PATH"] = str(DEV / "include")
        for script in ("./build.sh", "./bridge/build-layer.sh"):
            subprocess.run([script], cwd=work, env=env, check=True)
        yield work, env


def build_nvr(src_dir, stage_name, rebuild_dxvk=False):
    validate_stage_name(stage_name)
    src = validate_source(src_dir)
    builds = state_dir("builds")
    target = builds / stage_name
    if target.exists() or target.is_symlink():
        raise FileExistsError(target)
    with _workspace(src) as (work, env):
        bridge = src if (src / "bridge/bin/d3d11.dll").is_file() else LIVE
        if rebuild_dxvk:
            # Do not feed native Linux headers to the MinGW cross compiler.
            env.pop("CPLUS_INCLUDE_PATH", None)
            subprocess.run(["./bridge/build.sh", str(work / "bridge/bin")],
                           env=env, cwd=work, check=True)
            bridge = work
        with tempfile.TemporaryDirectory(dir=builds, prefix=".stage-") as tmp:
            stage = Path(tmp) / "runtime"
            copy_runtime(work, stage, bridge=bridge, fps=src)
            stage.rename(target)
    return target


def _route_fixtures(src, work):
    """test_route.py reads these two historical routes next to its checkout."""
    for route in ROUTES:
        source = src.parent / route
        if not source.is_dir():
            source = ARCHIVE / route
        dest = work.parent / route
        dest.mkdir(parents=True)
        for name in ("summary.csv", "camera.csv", "frames.csv"):
            path = source / name
            if not path.is_file():
                path = source / (name + ".gz")
            shutil.copyfile(path, dest / path.name)


def test_nvr(src_dir):
    src = validate_source(src_dir)
    scan_leaks(src)
    try:
        with _workspace(src) as (work, env):
            _route_fixtures(src, work)
            (work / "bridge/bin").mkdir(exist_ok=True)
            for cmd in (["as", "--64", "-o", "screen.o", "bridge/src/screen.s"],
                        ["ld", "-T", "bridge/src/screen.ld", "-o", "bridge/bin/screen.bin", "screen.o"]):
                subprocess.run(cmd, env=env, cwd=work, check=True)
            env.update(NVR_TEST_EXE=str(EXE), ASAN_OPTIONS="halt_on_error=1:detect_leaks=1",
                       UBSAN_OPTIONS="halt_on_error=1")
            # This suite builds with -fsanitize=address,undefined and runs
            # spirv-val on the freshly generated shaders for both Vulkan targets.
            result = subprocess.run(["./tests/run.sh"], env=env, cwd=work, check=True,
                                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
            for target in ("vulkan1.2", "vulkan1.3"):
                if f"PASS authored shaders and available AO tap rewrites {target}" not in result.stdout:
                    raise RuntimeError(f"No SPIR-V validation evidence for {target}")
            return result.stdout
    finally:
        scan_leaks(src)


test_nvr.__test__ = False
