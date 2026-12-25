"""Loopback companion commands and the Vulkan layer's file protocol."""

import csv
import io
import json
import math
import os
from pathlib import Path
import re
import socket
import tempfile
import time
from uuid import uuid4

ACTIVE_SESSION = Path.home() / ".local/state/nier-devbench/sessions/active.json"
MOTIONS = ("still", "orbit360", "pan_lr", "run_forward")


def _port() -> int:
    if override := os.environ.get("DEVBENCH_IPC_PORT"):
        return int(override)
    try:
        session = json.loads(ACTIVE_SESSION.read_text(encoding="utf-8"))
    except FileNotFoundError:
        return 17920
    return int(session.get("ipc_port", 17920))


def _deadline(timeout_s: float) -> float:
    if not math.isfinite(timeout_s) or timeout_s <= 0:
        raise ValueError("timeout_s must be positive and finite")
    return time.monotonic() + timeout_s


def _remaining(deadline: float, action: str) -> float:
    remaining = deadline - time.monotonic()
    if remaining <= 0:
        raise TimeoutError(f"Timed out waiting for {action}")
    return remaining


class CompanionClient:
    """One JSON object per line, one connection per command. Never retry mutations."""

    def __init__(self, port: int | None = None, timeout_s: float = 5.0):
        self.port = _port() if port is None else port
        if not 1 <= self.port <= 65535:
            raise ValueError("Invalid IPC port")
        self.timeout_s = timeout_s

    def _request(self, cmd: str, *, deadline: float | None = None, **args) -> dict:
        if deadline is None:
            deadline = _deadline(self.timeout_s)
        payload = {"cmd": cmd, **{k: v for k, v in args.items() if v is not None}}
        data = json.dumps(payload, allow_nan=False, separators=(",", ":")).encode() + b"\n"
        with socket.create_connection(("127.0.0.1", self.port), _remaining(deadline, cmd)) as sock:
            sock.sendall(data)
            buf = bytearray()
            while len(buf) < 1024 * 1024:
                sock.settimeout(_remaining(deadline, cmd))
                chunk = sock.recv(16384)
                if not chunk:
                    raise ConnectionError(f"Companion closed before completing {cmd}")
                buf.extend(chunk)
                if b"\n" in chunk:
                    break
            else:
                raise ValueError("Companion response exceeds 1 MiB")
        reply = json.loads(buf.partition(b"\n")[0])
        if not isinstance(reply, dict):
            raise ValueError(f"Invalid {cmd} reply")
        if reply.get("ok") is False or reply.get("error"):
            raise RuntimeError(f"{cmd}: {reply.get('error') or reply.get('message', 'failed')}")
        return reply

    def ping(self) -> dict:
        return self._request("ping")

    def state(self) -> dict:
        return self._request("state")

    def warp(self, phase_group: int, subphase: str, player_pos=None, transporter_id=None,
             timeout_s: float = 35.0) -> dict:
        end = _deadline(timeout_s)
        self._request("warp", phase_group=phase_group, subphase=subphase,
                      player_pos=player_pos, transporter_id=transporter_id, deadline=end)
        if transporter_id is not None:
            time.sleep(min(2.5, _remaining(end, "fast travel fade")))
        return self._settle(end, 20, phase_group if transporter_id is None else None)

    def teleport(self, x: float, y: float, z: float, rot_y: float | None = None) -> dict:
        return self._request("teleport", x=x, y=y, z=z, rot_y=rot_y)

    def camera_get(self) -> dict:
        return self._request("camera_get")

    def camera_set(self, eye, target, up=(0, 1, 0), fov=None, lock: bool = True) -> dict:
        return self._request("camera_set", eye=eye, target=target, up=up, fov=fov, lock=lock)

    def camera_unlock(self) -> dict:
        return self._request("camera_unlock")

    def camera_motion(self, mode: str, duration_s: float = 8.0, radius: float = 4.0,
                      speed: float = 1.0, amplitude: float = 1.0) -> dict:
        if mode not in MOTIONS:
            raise ValueError(f"Unknown motion {mode!r}")
        return self._request("camera_motion", mode=mode, duration_s=duration_s,
                             radius=radius, speed=speed, amplitude=amplitude)

    def wait_ready(self, timeout_s: float = 30.0, settle_frames: int = 30) -> dict:
        return self._settle(_deadline(timeout_s), settle_frames)

    def _settle(self, end: float, frames: int, phase: int | None = None) -> dict:
        stable = 0
        last_frame = None
        while True:
            state = self._request("state", deadline=end)
            ready = (state.get("in_gameplay") and not state.get("is_loading")
                     and not state.get("is_fading")
                     and (phase is None or state.get("phase_group", phase) == phase))
            frame = state.get("frame")
            if not ready:
                stable = 0
            elif frame is None or frame != last_frame:
                stable += 1
                if stable >= frames:
                    return state
            last_frame = frame if ready else None
            fps = min(120, max(10, state.get("fps") or 60))
            time.sleep(min(1 / fps, _remaining(end, "stable gameplay")))


def tail_frames(prof_dir: Path, start_mono_ns: int, end_mono_ns: int) -> list[dict]:
    """Collect complete records from all present logs in the inclusive time interval."""
    rows = []
    for path in Path(prof_dir).glob("frames-*.csv"):
        with path.open("rb") as stream:
            header = stream.readline().decode().strip().split(",")
            if "mono_ns" not in header:
                continue
            start = stream.tell()
            stop = stream.seek(0, os.SEEK_END)
            # Logs are ordered by monotonic time. Binary search to within a
            # block of the requested window even after hours of gameplay.
            low, high = start, stop
            while high - low > 65536:
                mid = (low + high) // 2
                stream.seek(mid)
                stream.readline()
                record = stream.readline()
                if record.endswith(b"\n") and int(record.split(b",")[header.index("mono_ns")]) < start_mono_ns:
                    low = stream.tell()
                else:
                    high = mid
            stream.seek(low)
            lines = io.TextIOWrapper(stream, encoding="utf-8", newline="")
            for row in csv.DictReader((line for line in lines if line.endswith("\n")), fieldnames=header):
                if None in row.values() or not row.get("mono_ns"):
                    continue
                if int(row["mono_ns"]) > end_mono_ns:
                    break
                if start_mono_ns <= int(row["mono_ns"]):
                    rows.append({k: float(v) if k.endswith("_ms") else int(v)
                                 for k, v in row.items()})
    return sorted(rows, key=lambda row: row["mono_ns"])


class ProfilerControl:
    def __init__(self, prof_dir: Path):
        self.prof_dir = Path(prof_dir).resolve()
        self.prof_dir.mkdir(parents=True, exist_ok=True)

    tail_frames = staticmethod(tail_frames)

    def _command(self, kind: str, line: str, done: Path, timeout_s: float) -> Path:
        end = _deadline(timeout_s)
        request = self.prof_dir / kind
        # Publish a complete command without clobbering another pending request.
        with tempfile.NamedTemporaryFile(dir=self.prof_dir, mode="w") as tmp:
            tmp.write(line + "\n")
            tmp.flush()
            if request.exists():
                raise FileExistsError(f"Profiler already has a pending {kind}")
            done.unlink(missing_ok=True)
            os.link(tmp.name, request)
            try:
                while not done.is_file():
                    time.sleep(min(.025, _remaining(end, done.name)))
                return done
            finally:
                try:
                    if request.samefile(tmp.name):
                        request.unlink()
                except FileNotFoundError:
                    pass

    def trigger_profile(self, tag: str, frames: int = 24, timeout_s: float = 30.0) -> Path:
        if not re.fullmatch(r"[a-zA-Z0-9_-][a-zA-Z0-9_.-]{0,179}", tag) or frames < 1:
            raise ValueError("Invalid profile tag or frame count")
        return self._command("request", f"profile {tag} {frames}",
                             self.prof_dir / f"{tag}.done", timeout_s)

    def capture_png(self, out_png: Path, timeout_s: float = 15.0) -> Path:
        from PIL import Image
        from .visual import FRAME_SIZE, ppm_to_png

        ppm = self.prof_dir / f"capture-{uuid4().hex}.ppm"
        done = Path(f"{ppm}.done")
        try:
            self._command("capture", str(ppm), done, timeout_s)
            with Image.open(ppm, formats=["PPM"]) as frame:
                if frame.size != FRAME_SIZE:
                    raise ValueError(f"Expected 2560×1440 capture, got {frame.size}")
            return ppm_to_png(ppm, out_png)
        finally:
            ppm.unlink(missing_ok=True)
            done.unlink(missing_ok=True)
