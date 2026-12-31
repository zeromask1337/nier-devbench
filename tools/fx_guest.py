"""Private SSH payload for devbench fx. All mutable runtime state stays on the clone."""
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess as sp
import sys
import tempfile
import time


def error(kind, _value, traceback):
    while traceback.tb_next:
        traceback = traceback.tb_next
    print(f"guest {kind.__name__} at line {traceback.tb_lineno}")


sys.excepthook = error

share = Path("/home/steamos/MacShare")
home = Path("/home/steamos")
os.umask(0o077)
if (platform.machine() != "aarch64" or Path.home() != home
        or not Path("/usr/lib/steamac/layer-release").is_file()):
    raise SystemExit("Expected an FX SteamOS guest")
# The SSH server can become ready before the virtio-fs mount.
for _ in range(40):
    if ((share / "request.json").is_file()
            and sp.check_output(["findmnt", "-no", "FSTYPE", "--target", share]).strip() == b"virtiofs"):
        break
    time.sleep(.25)
else:
    raise SystemExit("Expected a private virtio-fs share")

root = Path(tempfile.mkdtemp(dir=home, prefix="fx-run."))
os.chdir(root)
request = json.loads((share / "request.json").read_text())
args = request["argv"]
if args[0] not in ("sweep", "abba"):
    raise SystemExit("Expected a benchmark")
shutil.copytree(share / "db", "db")


def check_bundle():
    for name, digest in request["bundle"].items():
        if hashlib.sha256((root / "db" / name).read_bytes()).hexdigest() != digest:
            raise SystemExit("Changed guest bundle")


check_bundle()
state = root / "state"
os.environ.update(NVR_DEVBENCH_STATE_ROOT=str(state), DEVBENCH_IPC_PORT="17920",
                  DEVBENCH_HOST_TELEMETRY=str(share / "host-telemetry.json"),
                  DEVBENCH_HOST_HANDSHAKE="1")
cli = ["db/bin/devbench", "--backend", "fx-steamos"]
run = sp.run([*cli, *args], text=True, capture_output=True)
ids = re.findall(r"^DevBench evidence ([0-9a-f]{64})$", run.stderr, re.M)
if run.returncode or len(ids) != 1:
    # Never relay session logs, the Steam environment or arbitrary child output.
    # Match the most specific known prefix first. Paths, tags, IPC details
    # and environment values never become part of the controller message.
    labels = (
        "Unexpected CPU segment size", "Invalid or oversized CPU segment", "Changed CPU segment",
        "Missing CPU segment digests", "Unexpected CPU segment count", "Missing CPU calls",
        "Missing or incomplete CPU recording", "Enemy stop samples", "CPU row", "CPU log", "CPU CSV",
        "Guest busy during warmup", "Guest busy", "FX companion", "FX game service", "FX slot",
        "Expected title", "No matching FX", "FX Steam", "Missing FX", "Cannot acquire", "FX guard",
        "Missing or unsafe evidence", "Invalid FX telemetry", "Expected 1440p", "GPU gate rejected",
        "Incomplete GPU profile", "Incomplete diagnostic profile", "Timed out waiting for stable gameplay",
        "Timed out waiting for destination phase", "Expected destination phase", "Timed out waiting for camera lock",
        "Timed out waiting for camera path", "Timed out waiting for camera FOV",
        "Timed out waiting for camera up", "Timed out waiting for camera eye", "Timed out waiting for camera target",
        "Timed out waiting for", "Companion closed",
        "stabilize: arrival pending after phase mismatch", "stabilize: arrival pending after phase match",
        "stabilize: arrival pending after travel", "stabilize: arrival pending without phase data",
        "stabilize: arrival pending",
        "stabilize: cannot pin player", "stabilize: player in action 0xd3", "stabilize: scene loading",
        "stabilize: scene fading", "stabilize: not in gameplay", "stabilize: controlled player unavailable",
        "stabilize: player handle zero", "stabilize: player or phase changed",
        "stabilize: player lost after pose reset", "stabilize: scene mismatch", "warp:", "teleport:", "stabilize:", "state:",
        "Expected", "Missing", "FX", "Cannot", "Invalid", "Unsafe", "Failed", "No ",
    )
    reason = next((label.strip() for label in labels if "devbench: " + label in run.stderr), None)
    if reason in {"stabilize: arrival pending after phase mismatch", "Timed out waiting for destination phase",
                  "Expected destination phase"}:
        # Only the four gameplay groups and a bounded unsigned hash may
        # leave the guest. The raw subphase and location never do.
        where = "" if reason.startswith("Timed out") else r" at [a-z0-9_]{1,64}"
        observed = re.findall(
            rf"^devbench: {re.escape(reason)}{where} "
            r"observed (256|512|768|1024) (0|[1-9][0-9]{0,9})$", run.stderr, re.M)
        if len(observed) == 1:
            group, phase_hash = map(int, observed[0])
            if phase_hash <= 0xffffffff:
                reason = f"phase mismatch group {group} hash {phase_hash}"
    if "devbench: Companion did not start the requested CPU recording" in run.stderr:
        reason = "CPU recording failed to start"
    elif "devbench: cpu_status:" in run.stderr:
        reason = "CPU status failed"
    elif "devbench: cpu_stop:" in run.stderr:
        reason = "CPU stop failed"
    if not reason:
        reason = f"signal {abs(run.returncode)}" if run.returncode < 0 else "unclassified failure"
    print("guest benchmark: " + reason)
    raise SystemExit("Guest benchmark failed")
receipt, = ids
verified = sp.run([*cli, "verify", receipt, "--command", args[0]], timeout=60,
                  capture_output=True, check=True)
record = json.loads(verified.stdout)
summary = Path(run.stdout.strip())
if (record["argv"] != args or record["exit_code"] != 0 or record["backend"] != "fx-steamos"
        or record["qualification_tier"] != "exploratory" or record["nvml_available"] is not False
        or record["msaa_max"] != 4 or record["host_telemetry"] != os.environ["DEVBENCH_HOST_TELEMETRY"]
        or summary.parent.parent != state / "runs" or summary.name != "summary.json"
        or str(summary) not in record["artifacts"] or list(state.glob("sessions/*/prefix"))
        or sp.check_output(["systemctl", "--user", "list-units", "--no-legend",
                            "nier-devbench-*-game.service"]).strip()):
    raise SystemExit("Unexpected guest evidence or remaining session")
check_bundle()
(share / "guest").mkdir()
for suffix in (".json", ".out"):
    name = receipt + suffix
    shutil.copyfile(state / "evidence" / name, share / "guest" / name)
shutil.copytree(summary.parent, share / "result")
print(receipt)
