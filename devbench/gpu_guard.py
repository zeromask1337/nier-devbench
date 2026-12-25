"""Non-invasive GPU sampling and cooperative exclusion of NVR builds."""
from contextlib import contextmanager
import ctypes as c
import fcntl
import os
from pathlib import Path
import subprocess
import threading
import time


class NvmlSampler:
    def __init__(self, index=0):
        self.index = index
        self.nv = c.CDLL("libnvidia-ml.so.1")
        self.device = c.c_void_p()

    def _call(self, name, *args):
        status = getattr(self.nv, "nvml" + name)(*args)
        if status:
            raise RuntimeError(f"NVML {name} returned {status}")

    def __enter__(self):
        self._call("Init_v2")
        try:
            self._call("DeviceGetHandleByIndex_v2", self.index, c.byref(self.device))
        except BaseException:
            self._call("Shutdown")
            raise
        return self

    def __exit__(self, *exc):
        self._call("Shutdown")

    def read(self):
        def value(name, *args, result_type=c.c_uint):
            result = result_type()
            self._call("DeviceGet" + name, self.device, *args, c.byref(result))
            return result.value

        util = (c.c_uint * 2)()
        memory = (c.c_ulonglong * 3)()
        start = time.monotonic_ns()
        self._call("DeviceGetUtilizationRates", self.device, c.byref(util))
        self._call("DeviceGetMemoryInfo", self.device, c.byref(memory))
        return dict(mono_ns=start, gpu_pct=util[0], mem_busy_pct=util[1],
                    vram_mib=memory[2] // 2**20, core_mhz=value("ClockInfo", 0),
                    mem_mhz=value("ClockInfo", 2), temp_c=value("Temperature", 0),
                    power_w=value("PowerUsage") / 1000, pstate=value("PerformanceState"),
                    throttle_mask=value("CurrentClocksThrottleReasons", result_type=c.c_ulonglong),
                    probe_ns=time.monotonic_ns() - start)

    sample = read


class PmonGuard:
    def __init__(self, ignore_pids=(), index=0):
        self.ignore_pids = set(ignore_pids)
        self.index = index

    @staticmethod
    def parse(output, ignore_pids=(), index=0):
        active = []
        columns = None
        seen = False
        for line in output.splitlines():
            if line.lstrip().startswith("#"):
                fields = line.lstrip("# ").split()
                if fields[:2] == ["gpu", "pid"]:
                    columns = fields
                continue
            if not line.strip():
                continue
            if not columns or not {"command", "mem", "sm"} <= set(columns):
                raise ValueError("Missing pmon utilization columns")
            fields = line.strip().split(None, len(columns) - 1)
            if len(fields) != len(columns):
                raise ValueError(f"Invalid pmon row {line!r}")
            row = dict(zip(columns, fields))
            if int(row["gpu"]) != index:
                continue
            seen = True
            if row["pid"] == "-":
                continue
            pid = int(row["pid"])
            sm, mem = (int(row[k]) if row[k] != "-" else 0 for k in ("sm", "mem"))
            if pid not in ignore_pids and (sm > 0 or mem > 0):
                active.append(dict(pid=pid, sm=sm, mem=mem, command=row["command"]))
        if not seen:
            raise ValueError(f"No pmon rows for GPU {index}")
        return active

    def sample(self):
        output = subprocess.check_output(["nvidia-smi", "pmon", "-c", "1"],
                                         text=True, timeout=8)
        return self.parse(output, self.ignore_pids, self.index)


COMPILERS = {"cc1plus", "cc1", "clang++", "clang", "rustc", "ld.lld", "ninja",
             "glslangValidato", "glslangValidator", "x86_64-w64-ming", "lto1",
             "ld.gold", "g++", "gcc", "ld", "ld.bfd", "glslang", "glslc"}


def active_compilers():
    found = []
    for path in Path("/proc").glob("[0-9]*/comm"):
        try:
            name = path.read_text(errors="replace").strip()
        except (FileNotFoundError, ProcessLookupError, PermissionError):
            continue
        if name in COMPILERS:
            found.append(f"{path.parent.name} {name}")
    return sorted(found)


def lock_path():
    runtime = os.environ.get("XDG_RUNTIME_DIR", f"/run/user/{os.getuid()}")
    return Path(os.environ.get("NVR_BENCH_LOCK") or Path(runtime) / "nvr-benchmark.lock")


@contextmanager
def bench_lock(*, build=False, path=None):
    """Builders share the lab lock. A timing window requires exclusive access."""
    with open(path or lock_path(), "a+b") as handle:
        fcntl.flock(handle, (fcntl.LOCK_SH if build else fcntl.LOCK_EX) | fcntl.LOCK_NB)
        yield


def validate_sample(sample, competitors=(), compilers=()):
    reasons = []
    if sample["pstate"] not in (0, "P0"):
        reasons.append("pstate")
    if sample["core_mhz"] < 1400:
        reasons.append("core_mhz")
    if sample["mem_mhz"] < 3500:
        reasons.append("mem_mhz")
    if sample["throttle_mask"] != 0:
        reasons.append("throttle_mask")
    if competitors:
        reasons.append("competitors")
    if compilers:
        reasons.append("compilers")
    desktop = {"hyprland", "t3code-v2", "quickshell", "xwayland"}
    transient = not compilers and all(
        p["command"].split()[0].lower() in desktop for p in competitors)
    return dict(ok=not reasons, reasons=reasons, sample=sample,
                competitors=list(competitors), compilers=list(compilers),
                retryable=bool(reasons and transient))


class GateRejected(RuntimeError):
    def __init__(self, report):
        super().__init__("GPU pre-window gate failed", report)
        self.report = report


class GpuGate:
    """Use as a context manager for NVML. run_window retries the whole callback."""
    validate = staticmethod(validate_sample)

    def __init__(self, ignore_pids=(), *, sampler=None, pmon=None,
                 retries=3, backoff=0.5, interval=0.35, lock=None):
        if retries < 0 or interval <= 0 or backoff < 0:
            raise ValueError("Invalid GPU gate timing")
        self.sampler = sampler or NvmlSampler()
        self.pmon = pmon or PmonGuard(ignore_pids)
        self.retries, self.backoff, self.interval = retries, backoff, interval
        self.lock = lock

    def __enter__(self):
        self.sampler.__enter__()
        return self

    def __exit__(self, *exc):
        self.sampler.__exit__(*exc)

    def sample(self):
        competitors = self.pmon.sample()
        return validate_sample(self.sampler.read(), competitors, active_compilers())

    def pre_window(self):
        history = []
        for attempt in range(self.retries + 1):
            if attempt:
                time.sleep(self.backoff * 2**(attempt - 1))
            report = self.sample()
            history.append(report)
            if not report["retryable"]:
                break
        return dict(report, history=history)

    @contextmanager
    def window(self):
        """Collect boundary, periodic and compiler evidence. Reject on probe failure."""
        with bench_lock(path=self.lock):
            first = self.pre_window()
            record = dict(ok=False, pre=first, samples=[], retryable=False)
            if not first["ok"]:
                raise GateRejected(first)
            done = threading.Event()
            errors = []

            def monitor(probe, interval):
                try:
                    while not done.wait(interval):
                        probe()
                except Exception as exc:
                    errors.append(exc)

            def fast():
                record["samples"].append(validate_sample(
                    self.sampler.read(), compilers=active_compilers()))

            def slow():
                record["samples"].append(self.sample())

            # pmon can block for a second. Keep /proc checks and NVML independent.
            workers = [threading.Thread(target=monitor, args=(fn, delay), daemon=True)
                       for fn, delay in ((fast, self.interval), (slow, 1.0))]
            for worker in workers:
                worker.start()
            try:
                yield record
            finally:
                done.set()
                try:
                    fast()
                finally:
                    for worker in workers:
                        worker.join()
            if errors:
                raise RuntimeError("GPU monitoring failed") from errors[0]
            record["post"] = self.sample()
            failed = [s for s in [*record["samples"], record["post"]] if not s["ok"]]
            record.update(ok=not failed, retryable=bool(failed) and
                          all(s["retryable"] for s in failed))

    def run_window(self, measure):
        attempts = []
        for attempt in range(self.retries + 1):
            if attempt:
                time.sleep(self.backoff * 2**(attempt - 1))
            try:
                with self.window() as report:
                    result = measure()
            except GateRejected as exc:
                attempts.append(dict(ok=False, pre=exc.report))
                break
            attempts.append(report)
            if report["ok"]:
                return dict(ok=True, result=result, attempts=attempts)
            if not report["retryable"]:
                break
        return dict(ok=False, result=None, attempts=attempts)
