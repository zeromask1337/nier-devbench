"""Command line entry points. Load the launcher and analysis tools only on demand."""

import argparse
from dataclasses import asdict, is_dataclass
import json
import math
from pathlib import Path
import subprocess
import sys
import time
from typing import TYPE_CHECKING, Sequence

from .ipc import CompanionClient, MOTIONS, ProfilerControl, tail_frames

if TYPE_CHECKING:
    from .gpu_guard import GpuGate
    from .locations import LocationSpec

DEFAULT_SOURCE = Path.home() / "Projects/nier-vulkan-renderer"


def _number(text: str) -> float:
    value = float(text)
    if not math.isfinite(value):
        raise argparse.ArgumentTypeError("expected a finite number")
    return value


def _positive(text: str) -> float:
    value = _number(text)
    if value <= 0:
        raise argparse.ArgumentTypeError("expected a positive duration")
    return value


def _count(text: str) -> int:
    value = int(text)
    if value < 1:
        raise argparse.ArgumentTypeError("expected at least one pair")
    return value


def _vector(text: str) -> tuple[float, float, float]:
    try:
        x, y, z = map(_number, text.split(","))
    except ValueError as exc:
        raise argparse.ArgumentTypeError("expected X,Y,Z") from exc
    return x, y, z


def _motions(text: str) -> str:
    if any(item not in MOTIONS for item in text.split(",")):
        raise argparse.ArgumentTypeError(f"choose comma-separated motions from {', '.join(MOTIONS)}")
    return text


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="devbench", description="NieR DevBench · renderer benchmark tools")
    commands = parser.add_subparsers(dest="command", required=True)
    warp = commands.add_parser("warp", help="jump to a catalog location and wait for gameplay")
    warp.add_argument("location")
    warp.add_argument("--pos", type=_vector, metavar="X,Y,Z")
    commands.add_parser("state", help="inspect current companion state")
    camera = commands.add_parser("camera", help="inspect or control the gameplay camera")
    actions = camera.add_subparsers(dest="action", required=True)
    actions.add_parser("get")
    actions.add_parser("unlock")
    actions.add_parser("lock", help="lock the current camera pose")
    pose = actions.add_parser("set")
    pose.add_argument("--eye", type=_vector, required=True, metavar="X,Y,Z")
    pose.add_argument("--target", type=_vector, required=True, metavar="X,Y,Z")
    pose.add_argument("--up", type=_vector, default=(0, 1, 0), metavar="X,Y,Z")
    pose.add_argument("--fov", type=_number)
    pose.add_argument("--lock", action=argparse.BooleanOptionalAction, default=True)
    motion = actions.add_parser("motion")
    motion.add_argument("mode", choices=MOTIONS)
    motion.add_argument("--duration", "--seconds", type=_positive, default=8.)
    motion.add_argument("--radius", type=_number, default=4.)
    motion.add_argument("--speed", type=_number, default=1.)
    motion.add_argument("--amplitude", type=_number, default=1.)

    session = commands.add_parser("session", help="manage the isolated game session")
    session.add_argument("action", choices=("start", "stop", "status"))
    session.add_argument("--build", default="live-v31")
    for flag in ("profile", "capture", "vvl"):
        session.add_argument(f"--{flag}", action="store_true")

    for name, description in (
        ("sweep", "benchmark a build across locations"),
        ("abba", "interleave A/B/B/A measurement sessions"),
        ("discover", "rank shaders missing NVR coverage"),
        ("vvl", "run with Vulkan validation enabled"),
    ):
        sub = commands.add_parser(name, help=description)
        if name == "abba":
            sub.add_argument("--a", required=True)
            sub.add_argument("--b", required=True)
            sub.add_argument("--pairs", type=_count, default=2)
        else:
            sub.add_argument("--build", required=name == "sweep",
                             default="stock" if name == "discover" else "live-v31",
                             metavar="BUILD", help="stock, live-v31, or a staged build path")
        sub.add_argument("--locations", required=True, metavar="all|ID,ID,...")
        if name in ("sweep", "abba"):
            sub.add_argument("--motion", type=_motions, default="still", metavar="MODE[,MODE...]")
            sub.add_argument("--seconds", type=_positive, default=10.)
        if name == "sweep":
            sub.add_argument("--profile", action="store_true")
            sub.add_argument("--capture", action="store_true")
        sub.add_argument("--out", type=Path, metavar="DIR")

    build = commands.add_parser("build-nvr", help="build and stage a renderer")
    build.add_argument("--src", type=Path, default=DEFAULT_SOURCE)
    build.add_argument("--name", metavar="TAG")
    build.add_argument("--dxvk", action="store_true")
    test = commands.add_parser("test-nvr", help="run the renderer test suite")
    test.add_argument("--src", type=Path, default=DEFAULT_SOURCE)
    report = commands.add_parser("report", help="generate an offline HTML report")
    report.add_argument("run_dir", type=Path)
    report.add_argument("--out", type=Path, metavar="FILE")
    diff = commands.add_parser("diff", help="compare two screenshots and render 2× crops")
    diff.add_argument("png_a", type=Path)
    diff.add_argument("png_b", type=Path)
    diff.add_argument("--out", type=Path, default=Path("runs/diff"), metavar="DIR")
    return parser


def _camera(client: CompanionClient, args: argparse.Namespace) -> dict:
    match args.action:
        case "get":
            return client.camera_get()
        case "set":
            return client.camera_set(args.eye, args.target, args.up, args.fov, args.lock)
        case "lock":
            pose = client.camera_get()
            return client.camera_set(pose.get("eye") or pose.get("camera_eye"),
                                     pose.get("target") or pose.get("camera_target"),
                                     pose.get("up") or pose.get("camera_up", (0, 1, 0)),
                                     pose.get("fov", pose.get("camera_fov")), lock=True)
        case "unlock":
            return client.camera_unlock()
        case "motion":
            return client.camera_motion(args.mode, args.duration, args.radius, args.speed, args.amplitude)
    raise ValueError(args.action)


def _warp(client: CompanionClient, spec: "LocationSpec", pos=None) -> dict:
    if spec.transporter_id is None and (spec.phase_group is None or spec.subphase is None):
        raise ValueError(f"{spec.id} has no catalog phase or transporter")
    if spec.transporter_id is not None:
        cur = client.state()
        if (spec.phase_group is not None and spec.subphase is not None
                and (cur.get("phase_group") != spec.phase_group or cur.get("subphase") != spec.subphase)):
            client.warp(spec.phase_group, spec.subphase)
        return client.warp(None, None, player_pos=pos or spec.player_pos,
                           transporter_id=spec.transporter_id)
    cur = client.state()
    if cur.get("phase_group") == spec.phase_group and cur.get("subphase") == spec.subphase and cur.get("in_gameplay"):
        return cur
    return client.warp(spec.phase_group, spec.subphase, player_pos=pos or spec.player_pos)


def _measure(client: CompanionClient, layer: ProfilerControl, mode: str, seconds: float) -> dict:
    """Keep the burst profiler and PNG readback outside the frame-time sample."""
    client.camera_motion(mode, duration_s=seconds)
    start = time.monotonic_ns()
    time.sleep(seconds)
    end = time.monotonic_ns()
    # Present logs are flushed in batches. Wait for the first post-window record.
    deadline = time.monotonic() + 3
    while True:
        rows = tail_frames(layer.prof_dir, start, time.monotonic_ns())
        if rows and rows[-1]["mono_ns"] > end:
            break
        if time.monotonic() >= deadline:
            raise TimeoutError("No complete presentation log for the measurement window")
        time.sleep(.1)
    frames = [row for row in rows if row["mono_ns"] <= end]
    if len(frames) < 2 or any(row["result"] not in (0, 1000001003) or (row["swap_w"], row["swap_h"]) != (2560, 1440)
                              for row in frames):
        raise RuntimeError("Insufficient frames, failed present or non-1440p swapchain")
    # The first dt spans the start boundary and belongs partly to the warmup.
    dt = sorted(row["dt_ms"] for row in frames[1:])
    duration = (frames[-1]["mono_ns"] - frames[0]["mono_ns"]) / 1e9
    if duration <= 0 or dt[0] <= 0:
        raise RuntimeError("Invalid present timestamps")
    return dict(fps=len(dt) / duration, seconds=duration, frames=len(dt),
                p99_ms=dt[math.ceil(.99 * len(dt)) - 1], start_mono_ns=start, end_mono_ns=end,
                first_frame=frames[0]["frame"], last_frame=frames[-1]["frame"])


def _run_window(client: CompanionClient, layer: ProfilerControl, gate: "GpuGate",
                spec: "LocationSpec", mode: str, seconds: float, tag: str,
                *, profile: bool, capture_path: Path | None) -> tuple[dict, list[dict]]:
    evidence = []

    def prepare():
        cur = client.state().get("player_pos") or [0, 0, 0]
        dist = math.dist(cur, spec.player_pos) if len(cur) == 3 else 999.0
        if dist > 0.75:
            client.teleport(*spec.player_pos, rot_y=spec.player_rot_y)
        client.camera_set(spec.camera_eye, spec.camera_target, spec.camera_up, spec.camera_fov)
        client.wait_ready(settle_frames=12)

    def sample():
        prepare()
        return _measure(client, layer, mode, seconds)

    def burst():
        prepare()
        client.camera_motion(mode, duration_s=seconds)
        return layer.trigger_profile(tag)

    window = gate.run_window(sample)
    if not window["ok"]:
        raise RuntimeError(f"GPU gate rejected {tag}", window["attempts"])
    evidence.append({"tag": tag, "attempts": window["attempts"]})
    result = dict(window["result"], location=spec.id, motion=mode, tag=tag)
    if profile:
        from .profiler import analyze_profile

        measured = gate.run_window(burst)
        if not measured["ok"]:
            raise RuntimeError(f"GPU gate rejected profile {tag}", measured["attempts"])
        evidence.append({"profile": tag, "attempts": measured["attempts"]})
        result["profile"] = analyze_profile(layer.prof_dir, tag)
        if not result["profile"]["valid"]:
            raise RuntimeError(f"Incomplete GPU profile {tag} in {layer.prof_dir}")
    if capture_path:
        prepare()
        client.camera_motion("still")
        result["capture"] = layer.capture_png(capture_path).name
    return result, evidence


def _benchmark(args: argparse.Namespace) -> Path:
    from .gpu_guard import GpuGate
    from .locations import load_locations
    from .runner import SessionManager, STATE_ROOT

    catalog = load_locations()
    locations = list(catalog) if args.locations == "all" else args.locations.split(",")
    for location in locations:
        if location not in catalog:
            raise ValueError(f"Unknown location {location!r}")
        if not catalog[location].verified:
            raise ValueError(f"Cannot benchmark unverified location {location}")
    if args.command == "abba":
        builds = [args.a, args.b, args.b, args.a] * args.pairs
    else:
        builds = [args.build]
    capture = getattr(args, "capture", False)
    vvl = args.command == "vvl"
    profile = getattr(args, "profile", False) or args.command == "discover"
    out = args.out or STATE_ROOT / "runs" / f"{args.command}-{time.time_ns()}"
    out.mkdir(parents=True, exist_ok=True)
    summary = {"command": args.command, "results": [], "gpu_guard": [], "integrity": []}
    manager = SessionManager()
    for index, build in enumerate(builds):
        windows = []
        session = manager.start(build=build, profile=True, capture=capture, vvl=vvl)
        try:
            from .runner import _members, _scope

            client = CompanionClient(session["ipc_port"])
            layer = ProfilerControl(session["prof_dir"])
            own_pids = {p for p in (session.get("pid"), session.get("gamescope_pid")) if p}
            try:
                own_pids.update(_members(_scope(session["id"], "gs")))
                own_pids.update(_members(_scope(session["id"], "game")))
            except ValueError:
                pass
            if vvl:
                for location in locations:
                    spec = catalog[location]
                    client.camera_unlock()
                    _warp(client, spec)
                    client.camera_set(spec.camera_eye, spec.camera_target, spec.camera_up, spec.camera_fov)
                    client.wait_ready(settle_frames=6)
                    tag = f"{index:02}_{location}_vvl"
                    res = _measure(client, layer, "still", min(getattr(args, "seconds", 4.0), 4.0))
                    windows.append(dict(res, location=spec.id, motion="still", tag=tag,
                                        build=build, session=session["id"]))
            else:
                with GpuGate(ignore_pids=own_pids) as gate:
                    for location in locations:
                        spec = catalog[location]
                        client.camera_unlock()
                        _warp(client, spec)
                        for mode in getattr(args, "motion", "still").split(","):
                            seconds = getattr(args, "seconds", 10.)
                            tag = f"{index:02}_{location}_{mode}"
                            result, checks = _run_window(
                                client, layer, gate, spec, mode, seconds, tag, profile=profile,
                                capture_path=out / f"{tag}.png" if capture else None)
                            summary["gpu_guard"].extend(checks)
                            windows.append(dict(result, build=build, session=session["id"]))
        finally:
            manager.stop()
        summary["integrity"].append({"session": session["id"], "protected_paths": "verified"})
        logs = Path(session["log_dir"])
        proton_log = logs / "steam-524220.log"
        stderr_log = proton_log if proton_log.exists() else logs / "game.log"
        if build != "stock":
            from .nvr_counters import collect_counters

            dxvk = logs / "NieRAutomata_d3d11.log"
            ranges = {row["tag"]: (row["first_frame"], row["last_frame"]) for row in windows}
            counters = collect_counters(dxvk if dxvk.exists() else None,
                                        stderr_log if stderr_log.exists() else None, ranges)
            for row in windows:
                row.update(counters["locations"][row["tag"]])
            summary.setdefault("session_counters", {})[session["id"]] = counters["totals"]
        summary["results"].extend(windows)
        if vvl:
            vvl_errors = 0
            for log_path in (proton_log, logs / "game.log"):
                if log_path.exists():
                    with log_path.open(errors="replace") as log:
                        vvl_errors += sum("Validation Error" in line or "VUID-" in line for line in log)
            summary["vvl_errors"] = vvl_errors
    if args.command == "discover":
        from .discover import analyze_coverage

        summary["discover"] = analyze_coverage({r["location"]: r["profile"] for r in summary["results"]})
    path = out / "summary.json"
    path.write_text(json.dumps(summary, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    return path


def dispatch(args: argparse.Namespace):
    match args.command:
        case "state":
            return CompanionClient().state()
        case "camera":
            return _camera(CompanionClient(), args)
        case "warp":
            from .locations import get_location

            return _warp(CompanionClient(), get_location(args.location), args.pos)
        case "session":
            from .runner import SessionManager

            manager = SessionManager()
            if args.action == "start":
                return manager.start(build=args.build, profile=args.profile, capture=args.capture, vvl=args.vvl)
            return manager.stop() if args.action == "stop" else manager.status()
        case "sweep" | "abba" | "discover" | "vvl":
            return _benchmark(args)
        case "build-nvr" | "test-nvr":
            from .nvr_ops import build_nvr, test_nvr

            if args.command == "test-nvr":
                return test_nvr(args.src)
            return build_nvr(args.src, args.name or time.strftime("nvr-%Y%m%d-%H%M%S"), rebuild_dxvk=args.dxvk)
        case "report":
            from .report import generate_html_report

            return generate_html_report(args.run_dir, args.out)
        case "diff":
            from .visual import compare_images

            return compare_images(args.png_a, args.png_b, args.out)
    raise ValueError(args.command)


def main(argv: Sequence[str] | None = None) -> int:
    parser = build_parser()
    # argparse otherwise treats negative-leading CSV coordinates as option names.
    tokens = list(sys.argv[1:] if argv is None else argv)
    for i in range(len(tokens) - 2, -1, -1):
        if tokens[i] in ("--pos", "--eye", "--target", "--up") and "," in tokens[i + 1]:
            tokens[i:i + 2] = [f"{tokens[i]}={tokens[i + 1]}"]
    args = parser.parse_args(tokens)
    try:
        result = dispatch(args)
        if isinstance(result, (str, Path)):
            print(result)
        elif result is not None:
            print(json.dumps(asdict(result) if is_dataclass(result) else result, indent=2, default=str))
        return 0
    except (OSError, ValueError, RuntimeError, ImportError, KeyError, subprocess.SubprocessError) as exc:
        print(f"devbench: {exc}", file=sys.stderr)
        return 1
