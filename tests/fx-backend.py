"""Managed stock backend compatibility test, sent over SSH by fx-smoke.sh."""
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess as sp
import tempfile
import time

share = Path("/home/steamos/MacShare")
home = Path.home()
if (platform.machine() != "aarch64" or home != Path("/home/steamos")
        or not Path("/usr/lib/steamac/layer-release").is_file()
        or sp.check_output(["findmnt", "-no", "FSTYPE", "--target", share]).strip() != b"virtiofs"):
    raise SystemExit("Run tests/fx-smoke.sh --clone-only --backend")
os.umask(0o077)
root = Path(tempfile.mkdtemp(prefix="fx-backend.", dir=home))
os.chdir(root)
shutil.copytree(share / "db", "db")
os.environ["NVR_DEVBENCH_STATE_ROOT"] = str(root / "state")
os.environ["DEVBENCH_IPC_PORT"] = "17920"
cli = ["db/bin/devbench", "--backend", "fx-steamos"]
out = share / "result"
out.mkdir()


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def db(*args, stock=False, raw=False):
    result = sp.run([*cli, *args], text=True, capture_output=True, timeout=270)
    require(result.returncode == 0, f"{args} failed: {result.stderr[:500]}")
    receipt = re.search(r"^DevBench evidence ([0-9a-f]{64})$", result.stderr, re.M)
    require(receipt, f"No receipt for {args}")
    verify = [*cli, "verify", receipt[1], "--command", args[0]]
    if stock:
        verify += ["--build", "stock"]
    record = json.loads(sp.check_output(verify, timeout=30))
    require(record["exit_code"] == 0 and record["argv"] == list(args)
            and record["backend"] == "fx-steamos" and record["nvml_available"] is False
            and record["qualification_tier"] == "exploratory" and record["msaa_max"] == 4,
            "Wrong receipt")
    print(*args, "verified", receipt[1])
    for suffix in (".json", ".out"):
        shutil.copyfile(root / "state/evidence" / (receipt[1] + suffix), out / (receipt[1] + suffix))
    return result.stdout.strip() if raw else json.loads(result.stdout)


def stopped():
    require(not db("session", "status")["active"], "Session still active")
    require(not list((root / "state/sessions").glob("*/prefix")), "Private prefix remains")
    sp.run(["systemctl", "--user", "is-active", "--quiet", "gamescope-session.service"], check=True)
    require(not sp.check_output(["systemctl", "--user", "list-units", "--no-legend",
                                 "nier-devbench-*-game.service"]).strip(), "Orphan game unit")
    require((home / ".steam/steam.pid").read_text() == steam_pid, "Steam client changed")
    os.kill(int(steam_pid), 0)


def request(prof, name, text, marker):
    tmp = prof / "pending"
    tmp.write_text(text + "\n")
    tmp.rename(prof / name)
    deadline = time.monotonic() + 40
    while not (prof / marker).exists():
        require(time.monotonic() < deadline, "Missing " + marker)
        time.sleep(.25)


print("Starting managed session")
try:
    session = db("session", "start", "--profile", "--capture", stock=True)
    require(session["build"] == "stock", "Unexpected default build")
    steam_pid = (home / ".steam/steam.pid").read_text()
    require(session["gameplay_verified"] and db("session", "status")["active"], "Inactive session")
    require(db("state")["hooks_installed"], "Inactive companion")
    warp = db("warp", "flooded_city")
    require(warp["in_gameplay"] and warp["subphase"] == "80_30_AB_Submerge_City", "Warp failed")
    require(db("camera", "lock")["locked"], "Lock failed")
    require(db("camera", "motion", "still")["motion"] == "still", "Motion failed")
    prof = Path(session["prof_dir"])
    request(prof, "request", "profile pass 4", "pass.done")
    request(prof, "capture", str(prof / "frame.ppm"), "frame.ppm.done")
    db("analyze", "capture", str(prof / "frame.ppm"), "--out", str(prof / "frame.png"), raw=True)
    profile = db("analyze", "profile", str(prof / "pass.done"))
    require(profile["valid"] and profile["zero_residual_ticks"] and profile["meta"]["queries"] > 0,
            "Invalid stock burst")
    diff = db("diff", str(prof / "frame.ppm"), str(prof / "frame.png"), "--metrics-only", "--out", "diff")
    require(diff["resolution_ok"] and diff["max_delta"] == 0, "Lossy capture")
    print("Stock burst valid, lossless", diff["width"], diff["height"], "max delta", diff["max_delta"])
    shutil.copyfile(prof / "frame.png", out / "frame.png")
finally:
    db("session", "stop")
stopped()
path = db("sweep", "--build", "stock", "--locations", "flooded_city", "--seconds", "3",
          "--profile-draws", "--capture", "--warmup", "1", stock=True, raw=True)
summary = json.loads(Path(path).read_text())
require(summary["backend"] == "fx-steamos" and summary["qualification_tier"] == "exploratory"
        and summary["nvml_available"] is False and summary["msaa_max"] == 4, "Wrong cohort")
require(len(summary["gpu_guard"]) == 2 and summary["guest_warmup"], "Missing checks")
for gate in summary["gpu_guard"]:
    accepted = gate["attempts"][-1]
    require(accepted["ok"] and accepted["samples"] and "guest" in accepted["pre"]
            and "guest" in accepted["post"] and "sample" not in accepted["pre"], "Invalid guest guard")
row, = summary["results"]
require(row["profile"]["valid"] and row["profile"]["zero_residual_ticks"]
        and row["profile"]["meta"]["frames"] == 24 and (Path(path).parent / row["capture"]).is_file(),
        "Incomplete sweep")
stopped()
history = json.loads(sp.check_output([*cli, "history", "--json", "--command", "sweep"], timeout=30))
require(len(history) == 1 and history[0]["status"] == "verified" and not history[0]["sweep_key"],
        "Exploratory history check failed")
shutil.copytree(Path(path).parent, out / "sweep")
print("Managed stock session and sweep verified, Steam and Gamescope active, no game unit")
