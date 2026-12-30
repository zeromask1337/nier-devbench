# Profile simulation ticks

The companion times the normal scene call with QueryPerformanceCounter
(QPC) and samples engine counters on the simulation thread. These are elapsed
times, including waits and instrumentation overhead. A simulation tick can
span several presents or occur several times between presents. Use
[frame timelines](slow-frames.md) for presentation intervals and the process
CPU summary for scheduled thread time.

The [optional call sites](re-offsets.md#cpu-telemetry-and-optional-calls)
were checked against the stock Steam executable and exercised in a
[stock Proton smoke test](#live-check). Use an isolated DevBench session.
The extra calls add overhead, so keep these runs out of FPS comparisons.

## Record

On a supported Linux runner with the companion built, use a fresh session.

```sh
devbench session start --build stock --cpu-slices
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
| `--cpu-slices` | 15 | The same durations plus start offsets and the enemy-stop bit |

Both session backends clear inherited profiling settings. They pass
`DEVBENCH_CPU_LOG=Z:<prof_dir>/cpu.csv` for recording,
`DEVBENCH_CPU_PROFILE=1` for the extra calls and
`DEVBENCH_CPU_SLICES=1` for the extended CSV. The companion reads these once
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
Every 80,000 written rows the worker starts a fresh file with its own header.
The sequence is `cpu.csv`, `cpu.csv.1`, `cpu.csv.2` and so on. The zero-based
`segment` names the last segment written. `written` is cumulative and the
legacy `log_full` field stays false. Recording continues until stopped or a
file operation fails, including a name collision. Monitor free space. Analyze
each completed segment separately. Abrupt termination can lose queued rows.

Status includes the latest tick, QPC start, thread ID,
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

The original header above stays unchanged for `--cpu-log` and
`--cpu-profile`. The extended format appends these columns in order.

```csv
enemy_stop_flag,gameplay_offset_us,layout_offset_us,pre_cb_offset_us,combat_offset_us,beh1_offset_us,beh2_offset_us,obj_col_offset_us,world_col_offset_us,beh3_offset_us,beh4_offset_us,camera_offset_us,beh5_offset_us,vfx_offset_us
```

- Offsets are measured from scene start in microseconds. A skipped site has
  zero duration and zero offset. A measured site can start at zero too.
  Repeated calls leave an empty offset because their sum has no single start.
  `enemy_stop_ticks` counts rows with the observed bit set. Legacy files
  omit that statistic because they contain no flag samples.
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
- The parser accepts either exact UTF-8 header, unquoted rows,
  LF or CRLF and a complete final row without a newline. Tick and QPC values
  must increase. It rejects malformed or incomplete rows, non-finite numbers,
  out-of-range counters, files above 64 MiB, records above 16 KiB and logs
  above 250,000 ticks.
- Open the optional Chrome JSON trace in [Perfetto](https://ui.perfetto.dev/).
  It places the first scene start at zero and keeps the original QPC and
  engine counters in slice arguments. With `--cpu-slices`, single calls
  appear on the simulation thread at their measured offsets. Legacy rows
  and repeated calls use duration counters. Export streams all ticks in
  128-row batches and hashes the bytes as written. Check `trace_ticks` and
  `trace_truncated`. Existing trace paths are refused.

## Live check

A short diagnostic sweep collects a guarded GPU burst and the CPU log for
the entire session, including loading and travel. On macOS, follow the
[FX prerequisites](fx-steamos.md#before-running) first. Use a fresh output
directory. Omit `fx` on a Linux runner and use the emitted summary directory
for the CSV.

```sh
devbench fx sweep --build stock --locations flooded_city --profile-only \
  --cpu-slices --warmup 1 --out build/cpu-smoke
devbench verify "$FX_ID" --command fx --build stock
devbench analyze cpu build/cpu-smoke/result/cpu.csv --trace cpu.trace.json
devbench verify "$ANALYSIS_ID" --command analyze
```

Use the two IDs printed by the respective commands. The sweep requires
`--profile-only`, drains the recorder and binds the CSV and `cpu_recording`
status to the run. Verification checks the written count, measured sites,
drops, pending writes and errors. A sweep must fit in one segment so an
export cannot silently omit later files. Use session mode for long captures.

Two stock FX SteamOS checks exercised the same companion DLL. Both
recordings had consecutive ticks, zero drops and no pending writes. All
three guarded GPU bursts were valid.

| Locations | Scene ticks | Calls per child site | Vetoed ticks | Enemy-stop ticks | Trace slices |
|---|---:|---:|---:|---:|---:|
| Flooded City | 1,231 | 1,231 | 0 | 978 | 17,234 |
| Flooded City and Amusement Park | 1,405 | 1,355 | 50 | 1,014 | 19,020 |

In the second trace, the 50 vetoed ticks were exactly the ticks without a
gameplay slice. Both runs observed the enemy-stop bit set and clear.
These exploratory checks cover launch, travel, sampling and teardown on
Proton. They do not measure instrumentation overhead or certify writes to
the flag.

The local receipts below bind the original guest exports and saved traces.

| Locations | Controller evidence | Analysis evidence |
|---|---|---|
| `flooded_city` | `512a2589e654d44c48fe14ab2a1d67e9ba9fd37f20f28235a87386ee434e802d` | `f4a2ea04924f32fb9d33bff7bd41d0e223b2e2b9a4c3feaad6efbdb07c0c1e2b` |
| `flooded_city,amusement_park` | `454b955224dc536c2732aa416ac85606a2c219c81652463713df7af743a96ba3` | `9548e539962faa1a51585b833c0d009ab5164517b7f503c1458b8f5b85441a17` |
