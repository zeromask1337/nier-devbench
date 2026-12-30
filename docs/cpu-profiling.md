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
By default the worker starts a fresh file with its own header after 80,000
written rows. For shorter files, pass `--cpu-segment-rows N` to a recording
`session start` or to `sweep --profile-only --cpu-slices`. The accepted range
is 128 through 80,000. The launcher clears inherited settings and passes the
explicit value as `DEVBENCH_CPU_SEGMENT_ROWS`. Custom launchers can set that
variable directly. Invalid sizes leave recording disabled with `log_error`.

The sequence is `cpu.csv`, `cpu.csv.1`, `cpu.csv.2` and so on. The zero-based
`segment` names the last segment written and `segment_rows` gives the limit.
`written` is cumulative and the legacy `log_full` field stays false.
Recording continues until stopped or a file operation fails, including a
name collision. Monitor free space. Analyze each completed segment
separately. Abrupt termination can lose queued rows.

Status includes the latest tick, QPC start, thread ID,
`hap_ms`, `entities_live`, `enemies_registered`, `npcs_registered`, `sim_veto`
and `enemy_stop_flag`. The flag observes bit 29 in either native flag word.
The `enemy_stop_sources` object counts successfully written rows by source
(`neither`, `simulation_only`, `camera_only`, `both`). These four counts sum
to `written`. The last three sum to `enemy_stop_ticks` for the full extended
recording. The live flag can still change while recording is paused.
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
- `enemy_stop_observations` counts gameplay ticks with registered enemies,
  including the subset with the flag set. `set_edges` and `clear_edges`
  require adjacent tick numbers, the same thread, a nonzero gameplay
  duration, zero veto and an unchanged positive enemy count on both ticks.
  `complete_cycles` counts a set followed by a clear within such a sequence.
  A flag already set when recording starts cannot establish a full cycle.
  Registration counts cannot identify individual actors or prove that
  enemy AI stopped. See the [native flag checks](re-offsets.md#cpu-telemetry-and-optional-calls).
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
  --cpu-slices --cpu-segment-rows 128 --warmup 1 --out build/cpu-smoke
devbench verify "$FX_ID" --command fx --build stock
devbench analyze cpu build/cpu-smoke/result/cpu.csv --trace cpu.trace.json
devbench verify "$ANALYSIS_ID" --command analyze
```

Use the IDs printed by the two commands. The example uses small segments
to exercise rotation during a short run. Remove `--cpu-segment-rows 128` to
use the default. After draining the writer, the sweep reads exactly the
numbered files covered by `cpu_recording` and exports one `cpu.csv` with
one header. `cpu_segment_sha256` in the summary lists the original file
digests in order, including each header. Both Linux and FX verification
reconstruct the boundaries, check the hashes, counts, stop sources and
measured sites, and reject drops, pending writes or errors. Previous
single-file receipts still verify. The combined CSV must fit the analyzer's
64 MiB and 250,000-tick limits. Use session mode for longer recordings and
analyze individual files.

The [Windows check](../companion/README.md) separately feeds 80,001
synthetic rows through the real asynchronous writer under Wine. It verifies
the default 80,000-row file, the second header and the first row after
rotation, including tick continuity across repeated pause and resume calls.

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

### Rotation and native stop observations

A stock SteamOS FX run traveled from Flooded City to Amusement Park and
back, using 192 rows per segment. All three GPU bursts were valid. Nine
segments produced 1,547 consecutive ticks and the full trace. No rows were
dropped or pending. Bit 29 appeared in the simulation word alone on 1,019
ticks. Neither word had it set during the 412 non-vetoed gameplay ticks
with registered enemies. This is why a nonzero count across startup and
travel cannot certify a gameplay freeze.

An additional diagnostic used `--locations all --no-stabilize` to observe
all ten locations without pinning the player. All ten GPU bursts were
valid. The recorder wrote 2,489 consecutive ticks across ten files at
256 rows per file, with zero dropped or pending rows. All 13 subsystem
sites ran on every tick. Bit 29 appeared only in the simulation word on
1,031 ticks and was clear on all 1,116 gameplay ticks with registered
enemies. This verifies profiler operation without pinning. It cannot
establish that every scene reached its catalog subphase.

The corresponding pinned sweep stopped on `arrival pending`. A separate
`desert_center` run reproduced it with a phase mismatch at the start of
sample preparation. Neither run produced a successful receipt. The client
keeps its existing deadline and pin checks. It does not silently turn off
pinning, override the scene, or treat a failed pin as a successful run.
With Desert Center excluded, the default pinning workflow completed all
nine other locations. All nine GPU bursts were valid and the recorder
captured 2,349 consecutive ticks in ten files without drops. Both flag
words were clear on all 987 eligible ticks with registered enemies.

| Run | Controller evidence | Analysis evidence |
|---|---|---|
| 128 rows per segment, 11 files | `2866214f289c2c52fc1619d34dc923e5ea00c1db0d50ddebdf7d123bab6abeda` | `b214a7c27ed5abb88adb658cd6db5a4876243d12df3076a2395d95dab2a818c0` |
| 192 rows per segment, 9 files | `14d00e15779221a500bd031bdd939996b8ae15897dbd7d7c46f25378dae0dc23` | `cbf477ae1028f4d64803bd55ce9909970877c295486c2daf178b4cba9d56a317` |
| All locations, 256 rows per segment, 10 files | `b314dd4e2140cb0c1960e9e3643121d83eb6323e609f809da8c054ddd5e43d4a` | `01e26eba9359fe88aad08656c5f5ed6a10bf269f16b1b9ca2eb94baf8d4f5567` |
| Nine locations with pinning, 256 rows per segment, 10 files | `4548d21b6f03c9b0e3e4b79f7000240638a9ed308b9b54984ad17ed2caff25f6` | `fc0b76adb374c94d314ce34a6b15cfb6b3d39e1acc26fd1dc0a713b0cc8a292e` |

### Physical NVIDIA check

On Linux x86-64, a GeForce GTX 980 Ti with driver 580.196.11 ran the
stock Flooded City and Amusement Park sweep under Proton 11. Both guarded
bursts were valid and the protected-file checks passed. The writer recorded
1,191 consecutive ticks in ten files with a 128-row limit, zero drops and
zero pending writes. The full trace contained all 1,191 ticks. Of those,
799 showed only the simulation bit. All 275 eligible gameplay samples with
registered enemies had both bits clear.

To require physical NVIDIA coverage for the separate synthetic renderer
tests, use the following commands with the renderer checkout in `SRC`.

```sh
DB="$HOME/Projects/nier-devbench/bin/devbench"
"$DB" test-nvr --src "$SRC" --gpu --require-nvidia --dxvk --dxvk-cache blood-workflows
"$DB" verify "$ID" --command test-nvr --src "$SRC"
```

The renderer was clean at `33d487a1ff802cc3817ca42c07b11e7b59956ed7`.
The particle, sprite and six temporal test configurations reported the
same GPU model as NVML device 0. This checks model agreement and cannot
distinguish two physical cards of the same model. The suite included the
patched DXVK source tests. Private SPIR-V replay was not requested.

| Linux command | Verified evidence |
|---|---|
| `test-nvr` | `c6a41b4c9df2ea490c35172f4f48fd8b10c25cb51463ef65edc3f64275e1b035` |
| `sweep --build stock` | `ceff483d30a6b385a3472653dfc2708abb6915de53f868150fc1e6b750b365bd` |
| `analyze cpu` | `a0186cae7d90bc3e29fc808b26616869e5e5aafc34dd662913ea36cb82a6a6a9` |
