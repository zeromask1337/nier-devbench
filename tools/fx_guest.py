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
    for reason in ("Guest busy", "Expected", "Missing", "FX", "Cannot", "Invalid", "Unsafe", "Failed", "No "):
        if "devbench: " + reason in run.stderr:
            # Only select known messages, never print arbitrary child text.
            for message in ("Guest busy", "FX companion", "FX game service", "FX slot", "Expected title",
                            "Missing CPU calls", "Missing or incomplete CPU recording",
                            "No matching FX", "Guest busy during warmup", "FX Steam", "Missing FX", "Cannot acquire",
                            "FX guard", "Missing or unsafe evidence", "Invalid FX telemetry", "Expected 1440p"):
                if message in run.stderr:
                    reason = message
            print("guest benchmark: " + reason.strip())
            break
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
