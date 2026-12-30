# Profile simulation ticks

The companion times the normal scene call with QueryPerformanceCounter
(QPC) and samples engine counters on the simulation thread. These are elapsed
times, including waits and instrumentation overhead. A simulation tick can
span several presents or occur several times between presents. Use
[frame timelines](slow-frames.md) for presentation intervals and the process
CPU summary for scheduled thread time.

The [optional call sites](re-offsets.md#cpu-telemetry-and-optional-calls)
have been checked against the stock Steam executable on disk. Live operation,
overhead and engine ownership during transitions still need certification.
Use an isolated DevBench session for runtime checks.

## Record

On a supported Linux runner with the companion built, use a fresh session.

```sh
devbench session start --build stock --cpu-profile
devbench cpu-status
# Exercise the scene, then stop the recorder before stopping the game.
devbench cpu-stop
devbench session stop
```

Save the session's `prof_dir`. The new file is `cpu.csv` in that directory.
The following modes work independently of Vulkan `--profile`.

| Session option | Total patched calls | CPU recording |
|---|---:|---|
| Neither | 2 | Live counters and scene statistics through `cpu-status` |
| `--cpu-log` | 2 | Scene time and counters in CSV |
| `--cpu-profile` | 15 | Scene time, 13 additional timings and counters in CSV |

Both session backends clear inherited profiling settings. They pass
`DEVBENCH_CPU_LOG=Z:<prof_dir>/cpu.csv` for either recording option and
`DEVBENCH_CPU_PROFILE=1` for the extra calls. The companion reads these once
during normal IPC initialization. Only the exact value `1` enables the extra
calls. With a custom launcher, supply a new Windows path for the log in an
existing directory. The file is created exclusively. Setting just the profile
variable provides live timings without file output.

The loopback commands `cpu_status` (alias `cpu_stats`), `cpu_stop` and
`cpu_start` correspond to `devbench cpu-status`, `cpu-stop` and `cpu-start`.
They use the usual active session or `DEVBENCH_IPC_PORT`. Start resumes the
same file. Stop pauses enqueueing and waits up to two seconds on the IPC
worker for the last write. If the wait times out, check `pending` again.
A stopped recorder keeps its file open for reading. A new session is needed
for a new file or to change hooks.

Check `profile`, `recording`, `written`, `pending`, `dropped`, `log_full` and
`log_error` before using a capture. A 1,024-row queue drops incoming rows
when full. A separate writer formats and writes rows outside the queue lock.
A write failure stops recording. Recording also stops at 250,000 accepted
ticks (about 35 minutes at 120 ticks/s). Abrupt process termination can
lose pending rows. Status includes the latest tick, QPC start, thread ID,
`hap_ms`, `entities_live`, `enemies_registered`, `npcs_registered`, `sim_veto`
and `enemy_stop_flag`. The flag observes bit 29 in either native flag word.
No command changes these flags. Missing or invalid managers and implausible
counts read as zero. Each subsystem's `calls`, `total_us`, `max_us` and
`last_us` cover the companion lifetime, including paused recording periods.
Skipped calls leave the last observed duration unchanged.

## Analyze a saved CSV

```sh
devbench analyze cpu "$PROF_DIR/cpu.csv" --budget-ms 8.333 --trace cpu.trace.json
devbench verify "$ID" --command analyze
```

Use the evidence ID printed on stderr. The receipt covers the invocation,
JSON result, CSV and optional trace. Finish recording before analysis.
Appending more ticks or changing the trace invalidates that evidence.

```csv
tick,qpc_us,tid,scene_us,gameplay_us,layout_us,pre_cb_us,hap_ms,combat_us,beh1_us,beh2_us,obj_col_us,world_col_us,beh3_us,beh4_us,camera_us,beh5_us,vfx_us,entities,enemies,npcs,sim_veto
```

- `qpc_us` is the scene start in QPC microseconds. Timing columns use
  integer microseconds rounded to nearest, with a minimum of one for a
  measured call. Zero means skipped or uninstrumented. The native HAP
  accumulator is a float in milliseconds, separate from `pre_cb_us`.
- Offline `calls` counts nonzero tick samples per site. The companion sums
  repeated calls in one tick. Only live aggregates retain individual calls.
  Mean and linearly interpolated p50, p95 and p99 use called ticks only.
  An unused site reports zeros. `scene_pct` divides total site time by total
  scene time. Scene and gameplay include their children, so adding their
  percentages double counts work.
- `over_budget_ticks` counts durations strictly above the budget (default
  8.333 ms), globally for scene ticks and separately per site. Vetoed rows
  remain in all distributions. `vetoed_ticks` counts nonzero veto samples.
  Entity, enemy and NPC ranges include all recorded rows. `missing_ticks`
  includes pauses as well as drops.
- The parser accepts the exact UTF-8 header above, unquoted numeric rows,
  LF or CRLF and a complete final row without a newline. Tick and QPC values
  must increase. It rejects malformed or incomplete rows, non-finite numbers,
  out-of-range counters, files above 64 MiB, records above 16 KiB and logs
  above 250,000 ticks.
- Open the optional Chrome JSON trace in [Perfetto](https://ui.perfetto.dev/).
  It places the first scene start at zero and keeps the original QPC and
  engine counters in slice arguments. Subsystem durations appear as counter
  samples because the CSV lacks child start timestamps. The trace uses the
  first 4,096 ticks. Check `trace_ticks` and `trace_truncated`. Statistics
  always use the whole input. Existing trace paths are refused.
