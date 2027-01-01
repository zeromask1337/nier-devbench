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

| Session option | Instrumentation | CPU recording |
|---|---:|---|
| Neither | Scene and camera | Live counters and scene statistics through `cpu-status` |
| `--cpu-log` | Scene and camera | Scene time and counters in CSV |
| `--cpu-profile` | All profiling sites | Legacy CSV, live engine totals and allocation snapshot at stop |
| `--cpu-slices` | All profiling sites | Per-tick offsets, enemy-stop bit, engine timing totals and allocation snapshot at stop |

The two profiling modes also enable four [D3D11 texture and depth-copy
sites](rt-telemetry.md). With this companion, a successful `cpu-stop` in
either mode writes a cumulative `rt.json` beside the CPU recording.

Both session backends clear inherited profiling settings, including
settings in the FX systemd user manager. They pass
`DEVBENCH_CPU_LOG=Z:<prof_dir>/cpu.csv` for recording,
`DEVBENCH_CPU_PROFILE=1` for the extra calls and
`DEVBENCH_CPU_SLICES=1` for the extended CSV. The companion reads these once
during normal IPC initialization. Only the exact value `1` enables the extra
calls. With a custom launcher, supply a new Windows path for the log in an
existing directory. The file is created exclusively. Setting just the profile
variable provides live timings without file output.

After navigation, a recording session checks `cpu_status` on its own IPC
port. A stopped or failed recorder, a different hook or CSV mode, or a
segment size mismatch fails startup and triggers normal session cleanup.
An ordinary session sends no extra IPC request.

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
name collision. Monitor free space. Abrupt termination can lose queued rows.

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
JSON result, each input CSV and the optional trace. Finish recording before
analysis. Changing any input or the trace invalidates that evidence.

### Analyze a rotated recording

Take the zero-based `segment` from the drained `cpu-stop` response and add
one. For example, when `segment` is 3, read `cpu.csv`, `cpu.csv.1`,
`cpu.csv.2` and `cpu.csv.3` together.

```sh
devbench analyze cpu "$PROF_DIR/cpu.csv" --segments 4 --trace session.trace.json
devbench verify "$ID" --command analyze
```

By default the analyzer reads only the named CSV. With `--segments N` it
opens exactly those N files in order, validates the header and increasing
tick and QPC values across boundaries, and preserves gaps in the trace.
One timeline and one set of distributions cover every selected tick.
An enemy-stop interval can span files. The analyzer computes percentiles
from the frequencies of integer durations across all files. It never
averages per-file percentiles. `csv_sha256` identifies the named file.
For multiple inputs, `cpu_segment_sha256` lists all digests in order,
including the first. Verification checks each original file separately.

The parser holds one file at a time. The 64 MiB and 250,000-row limits
apply per file. A single analysis accepts up to 4,096 files and 250,000
distinct duration values per site to bound memory. Repeated values count
once toward that memory limit. Missing or invalid inputs fail the command
and trigger cleanup of any new partial trace.

### CSV columns and statistics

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
  `first_cycle` gives the first eligible pair, thread, count at the set
  and elapsed QPC time between the two sample starts. Use the tick numbers
  to find those samples in Perfetto. This measures the observed interval.
  The engine can change the bit between samples.
  A flag already set when recording starts cannot establish a full cycle.
  The nested `context` counts all consecutive same-thread transitions.
  It records the first cycle's tick numbers and whether registrations
  changed, a veto occurred, gameplay was skipped or the count was zero
  anywhere from the sample before the set through the clear. Reasons
  can overlap. Gaps and thread switches break a cycle and changes across
  them are counted separately. Zero can also mean an unavailable manager.
  Registration counts cannot identify individual actors or prove that
  enemy AI stopped. See the [native flag checks](re-offsets.md#cpu-telemetry-and-optional-calls).
- `qpc_us` is the scene start in QPC microseconds. Timing columns use
  integer microseconds rounded to nearest, with a minimum of one for a
  measured site. Repeated calls accumulate raw QPC ticks before rounding
  the per-tick total. Zero means skipped or uninstrumented. The native HAP
  accumulator is a float in milliseconds, separate from `pre_cb_us`.
- The top-level `hap_ms` object reports `samples`, `mean_ms`, `p50_ms`,
  `p95_ms`, `p99_ms` and `max_ms` at native precision. Only ticks with a
  measured `pre_cb_us` participate. A skipped parent can leave the previous
  HAP reading in memory. Zero readings on measured ticks count.
  `pre_callbacks_hap_pct` is 100 times the sum of those HAP times divided by
  the sum of parent times in the same units. It is null without a measured
  parent, including for `--cpu-log`. The two clocks can disagree slightly.
- Under `subsystems`, offline `calls` counts nonzero tick samples per site. The companion sums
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
- The parser accepts the exact 22, 36 and 51 column UTF-8 headers, unquoted rows,
  LF or CRLF and a complete final row without a newline. Tick and QPC values
  must increase. It rejects malformed or incomplete rows, non-finite numbers,
  out-of-range counters, files above 64 MiB, records above 16 KiB and logs
  above 250,000 ticks.
- Open the optional Chrome JSON trace in [Perfetto](https://ui.perfetto.dev/).
  It places the first scene start at zero and keeps the original QPC and
  engine counters in slice arguments. With `--cpu-slices`, single calls
  appear on the simulation thread at their measured offsets. The exporter
  shortens displayed spans at parent and sibling boundaries, including
  across rotated files. A call with no whole microsecond left is an
  instant event. The original `scene_us` and subsystem `measured_us` stay
  in the event arguments. This does not change the distributions. Legacy rows
  and repeated calls use duration counters. Export streams all ticks in
  128-row batches and hashes the bytes as written. Check `trace_ticks` and
  `trace_truncated`. Existing trace paths are refused. If the CSV changes
  before verification or the receipt cannot be saved, DevBench removes the
  trace it just created when that file is still unchanged.

### Render, GC and job intervals

The current `--cpu-slices` writer appends a further 15 fields to the
36-column header. All files in a rotated recording must use the same schema.

```csv
main_draw_us,main_draw_calls,ot_replay_us,ot_replay_calls,d3d11_flush_sample_us,d3d11_flush_samples,d3d11_flush_calls,mrb_full_gc_us,mrb_full_gc_calls,worker_join_us,worker_join_calls,lane0_work_us,lane0_work_calls,worker_work_us,worker_work_calls
```

`analyze cpu` reports these measurements under `engine_intervals`. Each
site reports individual `calls`, `total_ms`, `mean_call_us`, the number of
`active_intervals` and the largest interval sum in `max_interval_ms`.
The trace displays counters at publication boundaries. An interval contains
work reported since the previous scene publication, including startup for
the first row. Timings are process-wide and inclusive. Worker lanes can run
in parallel, and `main_draw` is also part of a job. Adding these elapsed
times or dividing them by `scene_tick` would double count work.

| Counter | What it covers |
|---|---|
| `main_draw` | Jobs registered with the exact MainDraw entry |
| `ot_replay` | The manager call enclosing the serial callback loop |
| `d3d11_flush_sample` | Only timed calls, one in 64 across seven callers. `d3d11_flush_calls` counts all calls. No extrapolation is applied. |
| `mrb_full_gc` | Calls from the inspected mruby collection site. Other VM work is outside this timer. |
| `worker_join` | Completion semaphore waits on the joining thread |
| `lane0_work`, `worker_work` | The two job dispatch paths, excluding idle worker waits |

Use the [call-site table](re-offsets.md#render-and-job-timers) for the
exact scope. Keep profiling disabled for A/B/B/A and throughput runs.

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
64 MiB and 250,000-tick limits. For longer recordings use session mode and
[analyze the rotated files together](#analyze-a-rotated-recording).

The [Windows check](../companion/README.md) separately feeds 250,001
synthetic rows through the real asynchronous writer under Wine. It verifies
three 80,000-row files and a final 10,001-row file. All four headers and
every tick are checked across repeated pause and resume calls.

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

Before the Desert Center catalog correction, the pinned sweep stopped on `arrival pending`. A separate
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
patched DXVK source tests. The follow-up below adds private replay.

| Linux command | Verified evidence |
|---|---|
| `test-nvr` | `c6a41b4c9df2ea490c35172f4f48fd8b10c25cb51463ef65edc3f64275e1b035` |
| `sweep --build stock` | `ceff483d30a6b385a3472653dfc2708abb6915de53f868150fc1e6b750b365bd` |
| `analyze cpu` | `a0186cae7d90bc3e29fc808b26616869e5e5aafc34dd662913ea36cb82a6a6a9` |

### Follow-up on the stock build

The [corrected Desert Center phase](re-offsets.md#destinations-from-the-installed-game)
preserves the original player and camera coordinates. A three-second FX
window confirmed the player pin, the requested phase, the camera pose
and the 45-degree vertical field of view at both ends. The window remains
exploratory because enemy AI was unfrozen and combat safety was unknown.

The full FX sweep also completed all ten locations with default pinning.
It recorded 2,572 consecutive ticks in 11 files at 256 rows per file,
with zero drops or pending writes. The trace contained 34,656 measured
slices. The stop bit was clear on all 1,027 eligible ticks with enemies.

A second NVIDIA run covered all ten catalog locations with default
pinning and 128-row segments. All ten GPU bursts were valid. The recorder
wrote 3,041 consecutive ticks in 24 files with zero dropped or pending
rows. All ticks reached the trace. There were 134 vetoed ticks. The
simulation word alone was set on 810 ticks, all with zero registered
enemies. Both words were clear on all 1,058 eligible ticks with enemies.
Reading the 24 original files with `--segments 24` reproduced the merged
CSV's trace byte for byte. The receipt covers all 24 inputs and the trace.

A separate synthetic recording crossed 250,000 ticks in four files.
Analysis exported 3,500,014 duration slices for all 250,001 ticks.
It retained an interval that began on tick 79,998 in the first file
and ended on tick 80,003 in the second.

The renderer test used the same clean revision and GPU with
`--gpu --require-nvidia --dxvk --dxvk-cache blood-workflows` and
[private replay](../README.md#replay-captured-shaders-in-renderer-tests).
All six selected modules emitted their exact replay pass lines. Verification
bound those lines to the original paths and SHA-256 values.

| Command | Verified evidence |
|---|---|
| FX Desert Center window | `0464a24f187147ebe9f7a7666b6c737ce1a2ac85b07861db5de381118320c642` |
| FX ten-location sweep | `ac730a38a7f5c99eef78f7b08dd09a1a5cc1cad8c912aa15a68ccce133160bae` |
| FX CPU analysis | `f837b004938d5f04a3d3f2e82fd9e9b8a86253dcc93ca6299511e5084b04c66d` |
| NVIDIA renderer tests with private replay | `0b1c1d8116a0e24a5e27684afbc6983b66bd3a1753785fc659a1cbd5195679aa` |
| NVIDIA ten-location sweep | `e7f9ba10f21daf31cf382447abefbd623594e1685ddc7ccc0ec853a753e9a337` |
| NVIDIA CPU analysis | `f819fa02965af9a8c105ff76f5344ba46fab8a3abaec0de3cbe1de90a8666eb3` |
| NVIDIA analysis of the original 24 files | `37caf810dae45d6a881ec8dab45fe351c60cdca1c875a571ed83676a845d2921` |
| Synthetic four-file analysis | `9bba4b78847f5c0ff463b1edf569f9de5191acab65590f0a27aff8beeaaa26e4` |

### Observe the Tower encounter

Use an isolated stock session with the extended CPU log. Save the
`prof_dir` reported by session start. The Tower restart is a story encounter
with combat. It has no reference camera. The `warp_only` section of the
catalog makes it available to `warp` while keeping the ten-location sweep
unchanged. No player coordinates, camera lock or stabilization are applied.

```sh
"$DB" session start --build stock --cpu-slices --proton-amd-contrib
"$DB" warp tower_9s
"$DB" cpu-status
# Allow the encounter to progress, then read the live flag and drain the log.
"$DB" cpu-status
"$DB" cpu-stop
"$DB" session stop
"$DB" analyze cpu "$PROF_DIR/cpu.csv" --trace tower.trace.json
"$DB" verify "$ID" --command analyze
```

Use the evidence ID of each command with `verify --command` and the
corresponding command name. Add `--build stock` when checking the session
start receipt. Omit the optional Proton flag if the stable installation
already supplies the component.

On the GTX 980 Ti, a passive run reached Game Over with bit 29 set in
the simulation word. A frame captured from that run showed the menu
while the engine still reported gameplay, 15 registered enemies and
zero simulation veto. Of 4,210 consecutive ticks, 462 met those gameplay
and registration conditions with the bit set. The recording contained one
eligible set edge and no eligible clear edge. The analysis receipt is
`bd0f222abb5dbedb08429f1b5731fe23ba87d452c11e103f9d79ac1bc5ae938e`.
Treat the flag as an observation of engine state. Even active gameplay
callbacks with a positive count cannot establish combat safety or grant
the companion ownership of the flag. DevBench never writes bit 29.
The optional [enemy behavior control](scene-quality.md#controlling-enemy-behavior)
records its own stop decisions separately from those two native inputs.

A second stock session used 128 rows per segment. After the set edge,
`warp city_ruins_crater` returned to a scene with the bit clear. The
simulation thread changed during travel. The analyzer counted the
change in `context.changes_across_threads` and correctly reported zero
complete cycles. The 32-file analysis covered 4,054 consecutive ticks.
Its receipt is `21c78c81426d0bfd9f83ef14589bf7ac8ed107e64f01ddfe6e6c5c989d3fd3c5`.

### Optional Proton AMD component

Some Steam installations omit `contrib/amdxcffx64.dll` even though the
stable launcher tries to copy it. On Linux, use `--proton-amd-contrib`
with `session start` or `sweep --profile-only` to run a private copy of
Proton 11.0 with its own prefix and caches. DevBench looks first in
installed stable Proton, then in Steam's installed Proton Experimental.
Only this DLL can come from Experimental. If neither package has a
nonempty regular file, the request fails. Neither installation changes.
DevBench checks the launcher and component digests after staging and
saves `proton_amd_sha256` in the session and sweep records. The workspace
is removed with the session. Reserve disk space for a runtime and prefix
copy on filesystems without reflinks.

```sh
"$DB" sweep --build stock --locations all --profile-only --cpu-slices \
  --cpu-segment-rows 128 --proton-amd-contrib --warmup 1 --out "$OUT"
"$DB" verify "$ID" --command sweep --build stock
```

The NVIDIA runs used the stable Proton 11.0-3 launcher, Wine and DXVK.
The optional component resolved the launcher's copy warning. Its presence
does not establish that the game executed AMD code.
