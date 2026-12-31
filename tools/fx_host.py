"""macOS subprocess adapter for devbench fx. No overrides for disks, shares or SSH."""
import hashlib
import json
import os
from pathlib import Path
import platform
import plistlib
import re
import shutil
import signal
import socket
import stat
import subprocess as sp
import sys
import tempfile
import time

APP = Path("/Applications/FX Steam Launcher.app/Contents")
VM = APP / "MacOS/steamac-vm"
LAYER = APP / "Resources/steamac-layer.img"
SOURCE = Path.home() / "Library/Application Support/es.fxgam.steamac/steamos.img"
MOUNT = "/home/steamos/MacShare"
FLAGS = ["--headless", "--share-mount", MOUNT, "--no-share-library", "--no-lan-remote-play",
         "--vulkan-driver", "kosmickrisp"]
SSH = ["/usr/bin/ssh", "-F", "/dev/null"]
USER = "steamos@127.0.0.1"
FORWARD = "127.0.0.1:17920:127.0.0.1:17920"
NULL = sp.DEVNULL
PARENT = os.getppid()
interrupted = False


def require(condition, reason):
    if not condition:
        raise RuntimeError(reason)


def interrupt(*_):
    global interrupted
    interrupted = True


def check_running():
    require(not interrupted and os.getppid() == PARENT, "FX controller interrupted")


def output(*args):
    return sp.check_output(args, timeout=5, stderr=NULL, text=True).strip()


def regular(path):
    info = path.lstat()
    require(stat.S_ISREG(info.st_mode) and path.resolve(strict=True) == path and info.st_size,
            f"Missing or redirected file {path.name}")
    return info


def fingerprint(path):
    info = regular(path)
    return (info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns)


def stopped():
    status = sp.run(["/usr/bin/pgrep", "-x", "steamac-vm"], stdout=NULL, timeout=5)
    require(status.returncode == 1, "Stop FX Steam Launcher before using devbench fx")


def private_clone(tmp):
    source = fingerprint(SOURCE)
    require(tmp.stat().st_dev == source[0] == regular(LAYER).st_dev and not SOURCE.samefile(LAYER),
            "Expected separate source and layer on the staging volume")
    device = output("/bin/df", "-P", str(tmp)).splitlines()[-1].split()[0]
    volume = plistlib.loads(sp.check_output(["/usr/sbin/diskutil", "info", "-plist", device], timeout=10))
    require(volume.get("FilesystemType") == "apfs", "FX requires APFS")
    disk = tmp / "disposable.img"
    stopped()
    sp.run(["/bin/cp", "-c", SOURCE, disk], check=True, timeout=10)
    clone = fingerprint(disk)
    require(source == fingerprint(SOURCE) and clone[0] == source[0] and clone[1] != source[1]
            and clone[2] == source[2] and regular(disk).st_nlink == 1, "Invalid APFS clone")
    return disk, source, clone


def counters(vm, swap, pressure):
    page = int(re.search(r"page size of (\d+) bytes", vm)[1])
    pages = dict(re.findall(r"^Pages (.+?):\s+(\d+)\.", vm, re.M))
    total, used = re.search(r"total\s*=\s*([\d.]+)M\s+used\s*=\s*([\d.]+)M", swap).groups()
    return dict(free_bytes=page * int(pages["free"]), compressed_bytes=page * int(pages["occupied by compressor"]),
                swap_total_mib=float(total), swap_used_mib=float(used),
                memory_free_pct=int(re.search(r"memory free percentage:\s*(\d+)%", pressure)[1]))


def observe():
    return dict(time_ns=time.time_ns(), thermal=output("/usr/bin/pmset", "-g", "therm"),
                **counters(output("/usr/bin/vm_stat"), output("/usr/sbin/sysctl", "-n", "vm.swapusage"),
                           output("/usr/bin/memory_pressure", "-Q")))


def metadata():
    info = plistlib.loads((APP / "Info.plist").read_bytes())
    launcher = dict(version=info["CFBundleShortVersionString"], revision=info["SteamacGitCommit"],
                    kosmickrisp=info["SteamacKosmicKrispRevision"])
    return dict(macos=output("/usr/bin/sw_vers", "-productVersion"), launcher=launcher,
                chip=output("/usr/sbin/sysctl", "-n", "machdep.cpu.brand_string"),
                cores=int(output("/usr/sbin/sysctl", "-n", "hw.ncpu")),
                ram_bytes=int(output("/usr/sbin/sysctl", "-n", "hw.memsize")),
                vm_flags=FLAGS, cpu_allocation="launcher default", memory_allocation="launcher default")


def log_events(log):
    regular(log)
    heap = critical = False
    with log.open(errors="replace") as stream:
        for line in stream:
            heap |= bool(re.search(r"(timestamp|counter).*heap.*(overflow|exhaust|full)", line, re.I))
            critical |= bool(re.search(r"kernel panic|fatal error|device lost|VK_ERROR_DEVICE_LOST|critical error", line, re.I))
    return dict(timestamp_heap_exhausted=heap, critical_error=critical)


def alive(group):
    try:
        os.killpg(group, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        # A denied probe cannot establish exit. Keep checking membership.
        return True


def stop_child(proc):
    if proc is not None and proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=3)
        except sp.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=3)


class Machine:
    def __init__(self, tmp):
        self.tmp = tmp
        self.log = tmp / "vm.log"
        self.share = tmp / "share"
        self.share.mkdir()
        self.control = tmp / "master"
        self.ssh = [*SSH, "-S", self.control, "-o", "BatchMode=yes", "-o", "ProxyCommand=false"]
        self.vm = self.master = self.remote = None
        self.groups = set()
        self.members = {}

    def capture_groups(self):
        # sshpass creates a separate session for SSH. Authentication retries
        # can leave short-lived leaders whose numeric PGIDs are later reused.
        # A leaderless group is ours only while a known member survives.
        parents = {child.pid for child in (self.vm, self.master) if child and child.poll() is None}
        members, children, leaders = {}, set(), {}
        saw_controller = False
        for line in output("/bin/ps", "-axo", "pid=,ppid=,pgid=,uid=,lstart=").splitlines():
            pid, parent, group, uid, started = line.split(None, 4)
            pid, parent, group = int(pid), int(parent), int(group)
            saw_controller |= pid == os.getpid()
            identity = (pid, uid, started.strip())
            members.setdefault(group, set()).add(identity)
            if pid == group:
                leaders[group] = identity
                if parent in parents or (pid == self.vm.pid and pid in parents):
                    children.add(group)
        if not saw_controller:
            raise ValueError("Incomplete process snapshot")
        for group, known in self.members.items():
            if group in leaders:
                if leaders[group] in known:
                    children.add(group)
            elif group in members and not known.isdisjoint(members[group]):
                children.add(group)
        self.groups = children
        self.members = {g: members[g] for g in children}

    def start(self, disk):
        with socket.socket() as tunnel, socket.socket() as ssh:
            tunnel.bind(("127.0.0.1", 17920))
            ssh.bind(("127.0.0.1", 0))
            port = str(ssh.getsockname()[1])
        stopped()
        # The password helper only sees the checked private disk. Never
        # put its response in a command, environment, log or exception.
        response = sp.check_output([VM, "--ssh-password", disk], stderr=NULL, timeout=10)
        match = re.search(rb"^\s*password\s+(\S+)", response, re.I | re.M)
        require(match, "FX password helper returned no password")
        password = match[1] + b"\n"
        del response, match
        check_running()
        self.vm = sp.Popen([VM, "--disk", disk, "--disk", f"{LAYER}:ro", *FLAGS,
                            "--ssh-port", port, "--share", self.share, "--log", self.log],
                           start_new_session=True, stdin=NULL, stdout=NULL, stderr=NULL)
        deadline = time.monotonic() + 100
        while time.monotonic() < deadline:
            check_running()
            self.capture_groups()
            require(self.vm.poll() is None, "FX VM exited during boot")
            if self.master is None or self.master.poll() is not None:
                # The foreground master stays a tracked process until shutdown.
                read_fd, write_fd = os.pipe()
                try:
                    os.write(write_fd, password)
                    self.master = sp.Popen(["sshpass", "-d", str(read_fd), *SSH, "-M", "-S", self.control, "-N",
                                        "-o", "ConnectTimeout=3", "-o", "ServerAliveInterval=5",
                                        "-o", "ServerAliveCountMax=2", "-o", "ExitOnForwardFailure=yes",
                                        "-o", "StrictHostKeyChecking=accept-new",
                                        "-o", f"UserKnownHostsFile={self.tmp}/known_hosts",
                                        "-o", "PreferredAuthentications=password", "-L", FORWARD,
                                        "-p", port, USER], pass_fds=(read_fd,), stdin=NULL, stdout=NULL, stderr=NULL)
                finally:
                    os.close(write_fd)
                    os.close(read_fd)
            if self.control.is_socket() and self.control_command("-O", "check", USER):
                return
            time.sleep(.5)
        raise RuntimeError("FX SSH startup failed")

    def control_command(self, *args):
        try:
            return sp.run([*self.ssh, *args], stdin=NULL, stdout=NULL, stderr=NULL, timeout=6).returncode == 0
        except (OSError, sp.TimeoutExpired):
            return False

    def benchmark(self):
        telemetry = metadata()
        telemetry["pre"] = observe()
        target = self.share / "host-telemetry.json"
        with Path(__file__).with_name("fx_guest.py").open("rb") as payload:
            self.remote = sp.Popen([*self.ssh, USER, "timeout 7200 python3 -I -"], stdin=payload,
                                   stdout=sp.PIPE, stderr=NULL)
        deadline = time.monotonic() + 7250
        published = None
        while self.remote.poll() is None:
            check_running()
            require(self.vm.poll() is None and time.monotonic() < deadline, "FX VM exited or timed out")
            self.capture_groups()
            if published is None and (self.share / "host-telemetry.json.ready").is_file():
                telemetry.update(post=observe(), **log_events(self.log))
                published = json.dumps(telemetry, indent=2).encode()
                with tempfile.NamedTemporaryFile(dir=self.tmp, delete=False) as pending:
                    pending.write(published)
                os.replace(pending.name, target)
            time.sleep(.5)
        receipt = self.remote.stdout.read().strip()
        if self.remote.returncode:
            detail = receipt.decode() if re.fullmatch(rb"guest [A-Za-z0-9 :]{1,60}", receipt) else "no diagnostic"
            raise RuntimeError(f"FX guest failed (status {self.remote.returncode}, {detail})")
        require(re.fullmatch(rb"[0-9a-f]{64}", receipt) and published is not None, "Missing FX receipt or observation")
        require(not any(log_events(self.log).values()), "Critical FX VM log event")
        return receipt.decode(), published

    def close(self):
        if self.vm is None:
            return
        # Keep reaping owned children after an error, but never use a stale
        # process-group snapshot to send a signal.
        errors = []

        def attempt(operation, *args):
            try:
                operation(*args)
                return True
            except (OSError, sp.SubprocessError, ValueError) as error:
                errors.append(type(error).__name__)
                return False

        def wait_vm():
            try:
                self.vm.wait(timeout=6)
            except sp.TimeoutExpired:
                pass

        attempt(self.capture_groups)
        if self.control.is_socket():
            self.control_command(USER, "systemctl poweroff --no-block")
            self.control_command("-O", "exit", USER)
            wait_vm()
        attempt(stop_child, self.remote)
        attempt(stop_child, self.master)
        denied = set()
        for sig in (signal.SIGTERM, signal.SIGKILL):
            verified = self.groups if attempt(self.capture_groups) else set()
            if self.vm.pid not in verified and self.vm.poll() is None:
                attempt(self.vm.send_signal, sig)
            for group in verified:
                try:
                    os.killpg(group, sig)
                except ProcessLookupError:
                    pass
                except PermissionError:
                    denied.add(group)
                except OSError as error:
                    errors.append(type(error).__name__)
            if sig == signal.SIGTERM:
                wait_vm()
        self.vm.wait(timeout=3)
        for _ in range(12):
            # A group can finish exiting while a signal is in flight. A
            # denied signal requires independent confirmation from ps.
            attempt(self.capture_groups)
            if denied.isdisjoint(self.groups) and not any(map(alive, self.groups)):
                break
            time.sleep(.25)
        else:
            raise RuntimeError("FX helper group still present")
        require(not errors, "FX teardown incomplete: " + ", ".join(errors))


def main(out, bundle, args):
    require(sys.platform == "darwin" and platform.machine() == "arm64", "FX requires Apple Silicon")
    require(out.is_absolute() and out.resolve() == out and not out.exists(), "Unsafe FX destination")
    require(regular(VM) and os.access(VM, os.X_OK) and shutil.which("sshpass"), "Missing FX VM or sshpass")
    stopped()
    os.umask(0o077)
    for sig in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
        signal.signal(sig, interrupt)
    with tempfile.TemporaryDirectory(prefix="devbench-fx.", dir="/private/tmp") as name:
        tmp = Path(name)
        machine = Machine(tmp)
        for file, digest in bundle.items():
            require(not Path(file).is_absolute() and ".." not in Path(file).parts, "Invalid bundle path")
            src = Path.cwd() / "build/linux-arm64" / file
            regular(src)
            dest = machine.share / "db" / file
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(src, dest)
            require(hashlib.sha256(dest.read_bytes()).hexdigest() == digest, "Changed FX input")
        require(os.access(machine.share / "db/bin/devbench", os.X_OK), "Missing guest CLI")
        regular(Path(__file__).with_name("fx_guest.py"))
        (machine.share / "request.json").write_text(json.dumps(dict(bundle=bundle, argv=args)))
        disk, source, clone = private_clone(tmp)
        try:
            machine.start(disk)
            receipt, telemetry = machine.benchmark()
        finally:
            failure = sys.exc_info()[1]
            try:
                machine.close()
            except (OSError, sp.SubprocessError, RuntimeError) as cleanup:
                if isinstance(failure, RuntimeError) and str(failure).startswith("FX guest failed ("):
                    raise RuntimeError(f"{failure}. FX teardown failed ({type(cleanup).__name__})") from cleanup
                raise
        check_running()
        require(source == fingerprint(SOURCE), "Source disk metadata changed")
        require(not machine.control.exists() and not any(log_events(machine.log).values()), "SSH or VM log check failed")
        out.mkdir(parents=True, mode=0o700)
        for directory in ("guest", "result"):
            folder = machine.share / directory
            require(folder.resolve(strict=True) == folder and folder.is_dir(), "Unsafe guest export")
            (out / directory).mkdir()
            for item in folder.iterdir():
                regular(item)
                require(item.name in (receipt + ".json", receipt + ".out") if directory == "guest"
                        else item.name == "summary.json" or item.suffix == ".png"
                        or (item.name == "cpu.csv" and "--cpu-slices" in args
                            and item.stat().st_size <= 64 * 1024 * 1024)
                        or (item.name == "rt.json" and "--cpu-slices" in args
                            and 0 < item.stat().st_size <= 2 * 1024 * 1024), "Unexpected guest artifact")
                shutil.copyfile(item, out / directory / item.name)
        (out / "host-telemetry.json").write_bytes(telemetry)
    require(not tmp.exists(), "FX clone cleanup failed")
    summary = dict(source_inode=source[1], clone_inode=clone[1], source_unchanged=True, clone_removed=True,
                   groups_reaped=True, ssh_closed=True, guest_receipt_sha256=receipt)
    (out / "vm.json").write_text(json.dumps(summary, indent=2))


if __name__ == "__main__":
    try:
        main(Path(sys.argv[1]), json.loads(sys.argv[2]), json.loads(sys.argv[3]))
    except RuntimeError as error:
        sys.exit(str(error))
    except Exception as error:
        # Keep guest arguments and paths out of diagnostics.
        import traceback
        lines = [str(f.lineno) for f in traceback.extract_tb(error.__traceback__) if f.filename == __file__]
        sys.exit(f"FX transport failed ({type(error).__name__} at {','.join(lines)})")
