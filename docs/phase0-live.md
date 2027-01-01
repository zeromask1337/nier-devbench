# Phase 0 live measurements

The [controlled follow-up](phase0-followup.md) repeats the host comparison
with enemy behavior held, tests the Desert renderer fix and tracks the
same depth resources across copies. The measurements below preserve the
original run conditions.

[DevBench PR #15](https://github.com/zeromask1337/nier-devbench/pull/15)
recorded the new CPU and allocation counters on Oasis. The
[PR #14 baseline](phase0-baseline.md) has the six-zone stock delta,
pass timings, VRAM and [Phase 1 instruction map](phase0-baseline.md#phase-1-instruction-map).
The timed runs here use distinct FPS windows. Enemy AI remained active,
so the comparisons are [exploratory](scene-quality.md). Forest Kingdom
is a stress case.

The [revised host met the aggregate ±0.3% target](#performance) with
zero Vulkan validation errors and zero active patches. Per-view changes
ranged from −3.230% to +2.503%. Flooded City slowed in both views
across both host revisions. The later [matched-input comparison](phase0-fixed-frame.md)
measured −0.055% and −0.033% for those same two views when the
renderer received identical commands. The earlier intervals here
include changes to the game world between launches.

[Engine timings by zone](#engine-timings-by-zone) ·
[Allocation table](phase0-resources.tsv) ·
[Mac FX](#mac-fx-pass-classification) ·
[Native FPS](#timed-native-control) ·
[Fast Quality FPS](#timed-views) ·
[Host validation](#revised-no-op-host)

## Evidence and reproduction

The [live receipt ledger](phase0-live-evidence.tsv) lists command arguments,
full DevBench evidence IDs, result paths and check exits. Run each command
with `DB="$HOME/Projects/nier-devbench/bin/devbench"` and prefix the
arguments with `"$DB"`. Use fresh tags and output paths on reruns.
On Oasis a private mount supplied each clean DevBench tree at that path.
On Mac a temporary link supplied the tested worktree at the same path.
Both arms of each A/B/B/A receipt were checked against their respective
source and staged build. Failed attempts remain in the ledger. A verified
receipt establishes which run completed. The ±0.3% performance test is
a separate decision.

| Build | Clean renderer revision | Role |
| --- | --- | --- |
| `p0-33d487a-20261231-142007` | `33d487a1ff802cc3817ca42c07b11e7b59956ed7` | NVR v3.3 control |
| `host-bb177f4-20261231-143023` | `bb177f4abe694202bb0972caf6ec3c4ee6a3b831` | First no-op host |
| `host-f40cc69-20261231-181956` | `f40cc699e50ed3d7b985f7a1237c29f050a7454c` | [NVR PR #5](https://github.com/zeromask1337/nier-vulkan-renderer/pull/5) |

The control used DevBench `cdd35fa` for its GPU and DXVK tests and build.
The first host used `972f643` and the revised host used `9635f25`.
All three ran `test-nvr --gpu --require-nvidia --dxvk`
and `build-nvr --dxvk` with the Blood workflows cache. The test runs did
not request private shader replay. The live checks used isolated launch
directories and no visual comparisons.

## Engine timings by zone

**Test serial replay in Forest Kingdom first.** MainDraw averaged about
4.30 ms per job there. Replay averaged about 4.06 ms per call. Both were
the longest of the six views in both modes. In Amusement Park, the
companion counted over 90,000 flush calls in each 24-tick sample. Use
Park to test how often a state cache would avoid work. These are elapsed
timings under instrumentation. They do not predict the savings from a patch.

Each cell gives **native 8× / fast Quality** for clean NVR v3.3 on Oasis.
MainDraw, serial replay and semaphore join are mean durations per completed
call. HAP is the native counter averaged over ticks with a measured parent.

| View | MainDraw ms | Replay ms | Join µs | HAP ms |
| --- | ---: | ---: | ---: | ---: |
| Amusement Park | 3.420 / 3.556 | 3.264 / 3.393 | 6.39 / 7.07 | 0.704 / 0.722 |
| City Ruins Center | 3.222 / 3.057 | 3.024 / 2.843 | 5.43 / 4.22 | 0.829 / 0.821 |
| Flooded City | 2.423 / 2.273 | 2.271 / 2.111 | 2.67 / 3.44 | 1.023 / 0.998 |
| Forest Kingdom | 4.298 / 4.290 | 4.070 / 4.061 | 4.39 / 4.01 | 1.151 / 1.243 |
| Desert Center | 2.818 / 2.661 | 2.581 / 2.423 | 5.68 / 4.33 | 0.627 / 0.650 |
| Abandoned Factory | 2.728 / 2.969 | 2.562 / 2.804 | 4.90 / 5.65 | 0.643 / 0.605 |

The two PR #15 diagnostic sweeps produced 5,970 native and 8,713 fast
ticks. Both recordings had zero gaps, drops or pending rows. The table
uses only the 24 consecutive present intervals in each still burst.
Every window contained 24 scene and gameplay starts and zero vetoes.
The mruby full-GC probe recorded no calls in these windows. The complete
recordings also cover startup, travel and streaming.

The timers accumulate **completed work between scene publications** across
threads. A call can cross a window boundary. Native City Ruins Center
had 23 MainDraw and replay calls each. Native Desert Center had 25 each.
All other windows had 24 each. These counts are preserved.

On the measured path MainDraw passes the `0x75E7B0` callback to
`0x24C350`. That callback can enter serial replay through `0x75E7ED`
→ `0x24E8A0`. Replay time is inclusive within that MainDraw path.
Worker lanes can run concurrently. Avoid adding the totals or treating
them as per-present CPU budgets.

The [engine table](phase0-engine.tsv) includes call counts, total and mean
durations, lane 0 and worker execution, sampled flush timings, HAP percentiles,
frame and tick bounds and receipt labels. DevBench analyzed each full CPU
file, each unmodified CPU subset and each matching frame timeline. All
29 receipts, including the existing control build, verified with exit 0.
Use `original-a` and the `interval-` rows in the [live ledger](phase0-live-evidence.tsv).

For each burst the frame subset includes the preceding present plus the
24 profiled presents. Clock offsets were interpolated from adjacent
monotonic and raw monotonic readings taken during that session. Each
subset contains the original CPU rows whose corrected start times fell
between the preceding present, inclusive, and the final present, exclusive.
All 12 selections matched the full files byte for byte. Clock alignment
remains approximate. The engine table records the SHA-256 digests of
those subsets and of `native.clocks` and `fast.clocks` in the parent
directory of the sweep outputs.

All 12 bursts supplied valid GPU timestamps. Native Desert again had
24 sample-shading violations and two unknown raster counts. Fast Desert
had two unknown counts. The new sweeps performed no additional layout
audit or FPS comparison. The [matched host comparison](#performance)
ran with CPU probes disabled.

## Live engine instrumentation on Oasis

The opt-in sweep used clean NVR `33d487a` with native 8× MSAA and
DevBench `9635f25`. All 209 tracked files in the private Oasis source
archive matched that commit. The six profile bursts had valid timestamps.
Desert again had 24 sample-shading violations and two unknown raster
sample counts. The other five passed the coverage audit. DevBench
verified the protected files.

The companion wrote 5,970 ticks in 47 segments with a 128-row limit, zero drops,
zero pending rows and no gaps. The merged CSV digest matched the separate
`analyze cpu` input and the trace covered every tick. These totals include
travel, startup and streaming. They describe overlapping jobs and calls.
Adding times would double-count some work.

| Measurement | Calls | Mean per call, µs | Total, ms |
| --- | ---: | ---: | ---: |
| MainDraw job | 32,085 | 716.591 | 22,991.824 |
| cOtManager replay | 32,085 | 663.378 | 21,284.497 |
| State flush, timed subset | 234,158 | 0.370 | 86.725 |
| mruby full GC at the measured call | 42 | 237.857 | 9.990 |
| Join wait | 2,035,438 | 6.673 | 13,582.043 |
| Lane 0 execution | 440,650 | 88.568 | 39,027.465 |
| Worker execution | 2,035,439 | 28.024 | 57,040.212 |

The flush counter recorded 14,986,069 calls. Only one call in 64 was
timed. The table gives raw elapsed time for that subset. Timer overhead
matters for sub-microsecond calls. The serial replay and MainDraw counts
matched, so the first Phase 1 experiment should isolate replay work within
MainDraw and measure its effect on the DXVK command stream.

Native HAP had 5,865 observations paired with a measured parent. Mean,
p50, p95, p99 and max were 0.5371, 0.5248, 1.1306, 1.2614 and 20.7880 ms.
HAP accounted for 99.517% of `pre_callbacks_hap` elapsed time. The GC
timer covers one caller and cannot explain the rest of the VM's work.

### D3D11 allocations and reference observations

Setup returned successfully once. The [resource tracker](rt-telemetry.md)
recorded the following cumulative logical sizes with no missing sizes,
factory failures, overflow or dropped detail.

| Resource | Detail records | Creations | Logical MiB |
| --- | ---: | ---: | ---: |
| Render targets, including resolves | 204 target IDs | 221 textures | 3,206.882 |
| DDS | 131 distinct descriptors | 7,092 textures | 2,357.992 |

The [allocation table](phase0-resources.tsv) contains all 221 target
textures and 131 DDS descriptors from this snapshot. Each primary and its
resolve share a target ID. For per-texture totals, multiply `logical_bytes`
by `count` and sum. The primary's `target_logical_bytes` already includes
its resolve. Blank target names correspond to null names in the snapshot.

Of 221 individual target textures, 90 had names. For example, ID 61
was `g_BloomTexture[0]` at 800×450 in DXGI format 26, 1× and 1.3733 MiB.
All 93 rows at 2560×1440 had null names. Use their target IDs and
descriptors. ID 156 was DXGI format 26 at 8×. The 17 full-resolution
8× primaries each had a separate 1× resolve. Formats 26, 28 and 41 used
112.5 MiB for each primary and 14.0625 MiB for each resolve. Format 61
used 28.125 and 3.515625 MiB. The tracker counts every creation, including
replacements. Use the NVML measurements for device occupancy.

The game made 17,573 depth copies. The observed paths imply 35,146
`GetResource` results without a balancing release inside that function.
The tracker took 275 temporary reference pairs on each of source and
destination. Both roles returned 3 on the first AddRef and 17,539 on the
last, with corresponding Release returns of 2 and 17,538. All probe pairs
balanced with no skips or pending samples. The counts justify tracking
object lifetimes next. Object identity across samples and releases
elsewhere remain unknown, so a net leak is unproven.

The full descriptor snapshot is `rt.json` beside the `pr15-native` summary.
Both the summary and receipt bind its SHA-256
`760297a56917a307b92e273e1be0cc73ff5f502708ce78e75c4d3ddfa38ae7c4`.
The analysis and trace use the `pr15-cpu` ledger entry.

## Mac FX pass classification

The M4 ran a fresh three-zone `fx sweep --build stock` using the
PR #15 guest bundle. Each row represents a 24-frame still diagnostic
in milliseconds per frame. The FX backend is exploratory. Its frame
times cannot be used for a performance comparison with Oasis.

| View | GPU | R27 | R32 effects | Bloom | Skin | AO |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Flooded City | 186.238 | 1.002 | 54.280 | 7.898 | 6.799 | No match |
| Amusement Park | 173.231 | 0.704 | 9.906 | 7.849 | 6.625 | No match |
| Desert Center | 124.117 | 0.956 | 9.518 | 8.423 | 6.998 | No match |

- Flooded City's 7,252 draws of `18183b5e…` accounted for 42.967 ms
  per frame in R32 effects. The separate `1cc62d19…` quad remained in
  R27 with 24 draws. The sprite has no established source name.
- Each Bloom group included 192 downsamples, 144 blur draws, 72 copies
  and 24 Bloom filter draws. The two dedicated Bloom shaders stayed
  out of Other in all three hotlists.
- The original FX profiles contained no known AO shader or recognized AO
  sequence. Their zero means unobserved. The [controlled FX runs](#fx-ambient-occlusion)
  below used explicit graphics settings.
- Each FX profile supplied eight [shader identities](gpu-pass-identity.md).
  Reanalyzing the corresponding saved stock Oasis profiles with PR #15
  gave ten identities per zone. Seven DXBC digests and stages matched
  between backends in every zone. For example, FX `693036b9…` and
  Oasis `2ffe48ef…` both map to `SelectCubeTex.cso`, DXBC SHA-256
  `4db61d568a98bea7ffbc61690cb8be504687bcc22d78d475ceb6d6e3f98ef998`.

The FX recording had 1,669 ticks in 14 segments without gaps or drops,
5,082 MainDraw and replay calls each, 398,037 join calls, 29 full GCs,
148 target textures and 5,939 DDS creations. It contained no depth copies.
HAP averaged 0.579 ms over 1,511 paired observations with a p99 of
2.430 ms. The controller verified protected paths, the guest receipt,
the unchanged source disk and disposal of the clone. The `fx-live` and
`fx-cpu` entries identify the export and trace. The three
`pr15-stock-*` entries cover the Oasis reanalysis. All five original
profile inputs per zone matched the earlier capture's recorded hashes.

### FX ambient occlusion

Stock FX rendered **72 complete five-draw AO sequences** with AO on.
With AO off, none of the four fragment modules appeared in the 72
control frames. Each run used a fresh clone, the same three still views,
2560×1440, AA off and 24 valid frames per view. The table gives draw counts
per view and the mean of the recorded `R12-R16_AO` pass in milliseconds
per frame. No AO timing is assigned to the off control.

| View | On draws | On ms/frame | Off draws |
| --- | ---: | ---: | ---: |
| Flooded City | 120 | 3.434 | 0 |
| Amusement Park | 120 | 3.387 | 0 |
| Desert Center | 120 | 3.599 | 0 |

In Amusement Park, frame 4075 contained no AO draws and frame 4077
contained two full sequences. The other 70 samples each contained one.
The means include all 24 samples per view, with no reassignment of time.

Each sequence had a 1280×720 R32F depth copy, three 1280×720 R8
draws (main and two blurs), then the 2560×1440 R8 upsample, all at 1×.
The four full fragment hashes and 24/24/48/24 draws per view match the
verified stock Oasis `pr15-stock-*` hotlists. The Oasis profiles recorded
0.620–0.718 ms per frame and named the last three shaders. The
[binding evidence](gpu-pass-identity.md#ambient-occlusion) also identifies
the depth copy. FX timestamps are exploratory under deferred tiling.
The controls collected no FPS windows.

The [ledger](phase0-live-evidence.tsv) entries `fx-ao-on` and `fx-ao-off`
use clean DevBench `80b1285`. The `-initial` pair on clean `6b53f22`
showed one sequence per frame with AO on and none with AO off.
All four controller receipts verified with `--command fx --build stock`,
including guest artifacts, protected paths and clone teardown. The stock
game used no renderer candidate. See the [FX instructions](fx-steamos.md#ambient-occlusion-controls)
to repeat the controls.

## Timed native control

These NVR v3.3 rates come from the A arm on clean `33d487a` with high FPS
enabled and native 2560×1440, 8× MSAA. The first complete A/B/B/A experiment
used four A windows per view. DevBench ran a separate GPU profile after
each six-second timing window. The [draw-level study](phase0-baseline.md)
used heavier instrumentation and its own windows. The measurements below
therefore describe the timed workload separately.

| Still view | FPS | P99 ms | GPU burst ms | Main | Render | DXVK command stream |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Amusement Park | 182.5 | 7.17 | 6.04 | 1.43 / 26.0% | 0.74 / 13.5% | 2.93 / 53.5% |
| City Ruins Center | 153.8 | 7.42 | 7.04 | 1.47 / 22.7% | 0.80 / 12.3% | 2.81 / 43.2% |
| Flooded City | 113.3 | 9.75 | 9.10 | 1.25 / 14.2% | 0.53 / 6.0% | 2.60 / 29.5% |
| Forest Kingdom | 112.3 | 9.91 | 8.97 | 2.10 / 23.6% | 0.85 / 9.6% | 3.90 / 43.8% |
| Desert Center | 157.1 | 7.87 | 7.14 | 0.95 / 14.9% | 0.42 / 6.6% | 2.00 / 31.5% |
| Abandoned Factory | 114.6 | 9.55 | 9.43 | 1.05 / 12.1% | 0.49 / 5.6% | 2.29 / 26.2% |

The CPU cells give scheduled CPU milliseconds per frame and percent of
one logical CPU. Main and render are DevBench thread classifications.
Render can fall back to another busy game thread when a named render
thread is missing. These scheduled CPU times differ from the elapsed
duration of a MainDraw job or a scene tick. DXVK command processing used
3.90 ms per frame in Forest, the highest of these views. Measure submission
and worker overlap there before estimating a CPU gain.

## Quality with FidelityFX FSR 3.1.4

The six-zone timed sweep used the same A build with
`NIER_FSR=quality` and `NIER_TEMPORAL=fsr3` on DevBench `972f643`.
The [NVR v3.3 release measurements](https://github.com/zeromask1337/nier-vulkan-renderer/blob/33d487a/README.md)
used `NIER_TEMPORAL=fast` for their published Quality rates. The two
backends use different reconstruction algorithms.

| View | Still FPS | Orbit FPS | Still P99 ms | Main | Render | DXVK command stream |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Amusement Park | 167.48 | 163.55 | 7.50 | 1.42 / 23.9% | 1.00 / 16.7% | 3.01 / 50.4% |
| City Ruins Center | 147.79 | 149.91 | 7.77 | 1.47 / 21.7% | 0.94 / 13.8% | 2.82 / 41.7% |
| Flooded City | 125.80 | 137.36 | 8.68 | 1.25 / 15.7% | 0.92 / 11.5% | 2.55 / 32.0% |
| Forest Kingdom | 121.85 | 141.93 | 8.93 | 2.01 / 24.5% | 1.12 / 13.7% | 3.72 / 45.3% |
| Desert Center | 148.78 | 148.35 | 8.09 | 0.93 / 13.8% | 0.91 / 13.5% | 1.91 / 28.4% |
| Abandoned Factory | 141.54 | 154.86 | 8.00 | 1.04 / 14.7% | 1.06 / 15.0% | 2.41 / 34.2% |

Each row has one six-second window per motion. CPU columns refer to the
still view. All 24 GPU guards succeeded on their first attempt, after a
stable 15-second warmup. The input layout was single-sample 1712×960
in all 12 bursts, verified with `analyze profile`. All 12 windows carried
the same scene caveats as native. Do not treat this as a paired comparison.

## Quality with the fast temporal upscaler

The control used `NIER_FSR=quality` and `NIER_TEMPORAL=fast` on clean
DevBench PR #14. Both Quality modes target 2560×1440. All six fast
diagnostic bursts passed the single-sample 1712×960 input check.
The 9,295-tick CPU trace had no gaps or dropped rows. Each window had
24 scene ticks and 24 present intervals. These are separate from the
timed run. [Sampling rules](phase0-baseline.md#sampling-and-limits)
and [detailed results](phase0-profiles.tsv) use the same definitions
as the original baseline. The `fast-` receipt labels refer to the
[live ledger](phase0-live-evidence.tsv).

| View | GPU ms | R26 ms | Effects ms | Largest shader attribution, ms | Scene ms | Scene share | Peak MiB |
| --- | ---: | ---: | ---: | --- | ---: | ---: | ---: |
| Amusement Park | 5.46 | 1.08 | 0.14 | Other `b57d6616ab02` 0.360 (scope) | 2.53 | 49.4% | 3,537 |
| City Ruins Center | 5.36 | 1.11 | 0.38 | R09 `e0d27fbfbe25` 0.375 (draw) | 2.48 | 48.6% | 3,793 |
| Flooded City | 6.25 | 1.17 | 1.65 | R32_Effects `f45ef52a6e69` 0.679 (draw) | 2.68 | 44.0% | 3,792 |
| Forest Kingdom | 6.91 | 1.69 | 1.00 | R32_Effects `d23ca03f9f91` 0.574 (draw) | 3.03 | 47.3% | 3,784 |
| Desert Center | 5.59 | 1.03 | 0.45 | R09 `e0d27fbfbe25` 0.444 (draw) | 2.01 | 37.1% | 3,784 |
| Abandoned Factory | 5.93 | 1.97 | 0.47 | R26 `a03d23c6dd22` 0.692 (draw) | 2.12 | 37.9% | 3,768 |

Scene ticks consumed the largest share in Park and City. Factory's R26
still took 1.97 ms and Flooded City's effects took 1.65 ms. The GPU and
CPU can overlap, so a high scene share alone does not establish a CPU limit.

The GPU guard stopped the first timed attempt during Forest orbit after
detecting a competing process. That command exited 1, verification rejected
its receipt and it contributed no samples.

### Timed views

The fresh run kept all 12 views under the same settings. Its 15-second
warmup stabilized. All 24 GPU guards accepted their final windows.
`analyze profile` confirmed 1712×960 single-sample color and depth
in every burst. CPU columns refer to the still view.

| View | Still FPS | Orbit FPS | Still P99 ms | Main | Render | DXVK command stream |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Amusement Park | 203.17 | 210.33 | 6.32 | 1.40 / 28.5% | 0.75 / 15.2% | 3.18 / 64.6% |
| City Ruins Center | 203.24 | 193.88 | 5.97 | 1.50 / 30.5% | 0.72 / 14.7% | 2.92 / 59.4% |
| Flooded City | 190.92 | 202.72 | 6.28 | 1.21 / 23.2% | 0.81 / 15.5% | 2.55 / 48.7% |
| Forest Kingdom | 155.08 | 174.21 | 7.70 | 2.06 / 32.0% | 0.86 / 13.3% | 4.11 / 63.7% |
| Desert Center | 248.33 | 251.11 | 5.19 | 0.94 / 23.3% | 0.80 / 19.8% | 1.87 / 46.4% |
| Abandoned Factory | 203.86 | 229.84 | 5.69 | 1.01 / 20.7% | 0.92 / 18.9% | 2.27 / 46.2% |

The fast backend reached 200 FPS in several views. Forest remained below
that mark for both motions and had the busiest command stream in the
still views. The 4.11 ms of scheduled DXVK work there and the 3.03 ms
diagnostic scene tick cover different periods. Measure submission and
GPU overlap in the same interval before estimating the possible gain.

## Revised no-op host

The independent Gemini 4 Neon architecture, Win64 ABI and loader-safety
review approved `f40cc69`. This revision uses one heap buffer at startup
and a single exported initializer. It registers no active engine patches.

Both `final-test` and `final-build` verified on clean source. The tests
included the host, NVIDIA particle and sprite checks, six temporal GPU
configurations and patched DXVK source tests. The stage SHA-256 was
`6a766b28dc6266fa3206bc8a88011adb3e9ffd1f9e6f960fa4ad432903d9371a`.

### Vulkan validation

The `final-vvl` receipt and summary confirm that Core Checks and
Synchronization were active in the six-zone validation run. DevBench
reported zero validation errors and verified protected paths. The
initializer verified the pinned executable SHA-256, the `0x2554F0` entry
and the `0x255F4D` caller. `NVR_OPT_STATE_FLUSH` was neither requested
nor enabled. The DLL reported zero active patches.

Each 24-frame burst had valid per-draw timings, zero missing or skipped
queries, observed 8× color and depth draws and no sample-shading
violations or unknown raster samples. These validation visits used
camera-only setup with the player unpinned and enemy AI active. They
are unsuitable for timing comparisons and cannot resolve the separate
[Desert diagnostic failures](phase0-baseline.md#sampling-and-limits).

The six independent `analyze profile` checks required the 8,8,8 sample
layout at 2560×1440. All matched, with 4,821 to 19,297 draws per zone.
See the six `final-vvl-<zone>` rows in the live ledger.

### Performance

**Both aggregate FPS changes were within ±0.3%.** Geometric-mean FPS
moved from 145.326 to 145.531 (+0.141%).
Pooled FPS moved from 147.194 to 147.373 (+0.121%).
The mean change in P99 frame time was −0.038 ms.

DevBench marked the comparison **exploratory**. Enemy AI was active
in all 96 windows. Forest contributed 16 windows with a known combat
risk, and the other 80 lacked a confirmed quiet scene. Ten of 12 views
fell outside the band in either direction. A uniform zero-regression
claim would require better scene control.

A is NVR v3.3 `33d487a`. B adds the no-op host from `f40cc69`.
Deltas are B relative to A. Lower P99 is better.

| Zone | Motion | A FPS | B FPS | FPS change | P99 change, ms |
| --- | --- | ---: | ---: | ---: | ---: |
| Amusement Park | Still | 186.02 | 187.70 | +0.904% | −0.117 |
| Amusement Park | Orbit | 173.78 | 173.36 | −0.241% | +0.060 |
| City Ruins Center | Still | 151.60 | 153.63 | +1.343% | −0.055 |
| City Ruins Center | Orbit | 168.87 | 163.42 | −3.230% | +0.056 |
| Flooded City | Still | 112.91 | 109.99 | −2.582% | +0.179 |
| Flooded City | Orbit | 140.10 | 136.64 | −2.471% | +0.084 |
| Forest Kingdom | Still | 113.52 | 115.28 | +1.547% | −0.069 |
| Forest Kingdom | Orbit | 150.26 | 152.47 | +1.473% | −0.324 |
| Desert Center | Still | 156.80 | 157.62 | +0.524% | +0.040 |
| Desert Center | Orbit | 155.49 | 155.88 | +0.246% | −0.020 |
| Abandoned Factory | Still | 114.25 | 117.11 | +2.503% | −0.113 |
| Abandoned Factory | Orbit | 142.65 | 145.33 | +1.878% | −0.174 |

The largest drop was City Ruins Center in orbit. One B window there ran
at 151.27 FPS and the other three at 164.54–169.79 FPS. All four count.
Flooded City was slower with both host revisions in both views. The
revised host's separate GPU bursts showed 0.152 ms more R32 effects
time in the still view and 0.134 ms more in orbit. Recheck that workload
with repeatable actor and effects states before attributing a cause.

Two A/B/B/A blocks covered six locations, each with a still camera and
a 360° orbit. Each session warmed up for 15 seconds. Each view supplied
four six-second windows per build. All eight warmups stabilized and
all 192 GPU guards succeeded on their first attempt at 1455/3601 MHz.
Each window had a separate valid 24-frame GPU burst. The run omitted
CPU probes, image capture and strict scene rejection.

DevBench verified protected paths in all eight sessions. Only B had
host records. Each of its four sessions passed the executable and
instruction checks with zero requested, enabled or active patches.
Both builds verified against the `final-abba` receipt. The independent
`final-compare` output matched the comparison in that summary.

## First host revision

The initial clean `bb177f4` host missed the requested ±0.3% band.
Geometric-mean FPS moved from 145.133 to 144.416 (−0.494%) and pooled FPS
from 146.980 to 146.128 (−0.580%). Mean P99 changed by −0.022 ms.
DevBench marked all 96 rows exploratory because enemy AI remained active.
Forest has combat risk. The other locations lack a confirmed quiet scene.
The changes span both directions, so the result cannot establish causation.

| View | Still A → B FPS | Change | Orbit A → B FPS | Change |
| --- | ---: | ---: | ---: | ---: |
| Amusement Park | 182.47 → 179.22 | −1.782% | 173.95 → 170.42 | −2.027% |
| City Ruins Center | 153.84 → 152.61 | −0.795% | 169.65 → 169.30 | −0.208% |
| Flooded City | 113.32 → 110.73 | −2.284% | 137.73 → 134.69 | −2.204% |
| Forest Kingdom | 112.27 → 115.10 | +2.521% | 150.01 → 150.63 | +0.413% |
| Desert Center | 157.10 → 155.56 | −0.980% | 155.69 → 156.01 | +0.206% |
| Abandoned Factory | 114.58 → 116.10 | +1.328% | 143.12 → 143.14 | +0.009% |

The first attempt timed out during navigation before sampling. The retry
kept the same settings, all 12 scenarios and all four observations per arm.
All eight 15-second warmups stabilized and all 192 GPU guards accepted
their first attempt. Core and memory clocks held at 1455 and 3601 MHz.
Every B session reported the expected image hash, both instructions matched,
and zero active patches. All eight protected-path checks passed.

This experiment used the private DevBench `972f643` harness. The verified
`compare --json` output matched the comparison in the verified A/B/B/A
summary. The earlier six-zone validation on this host reported zero
errors. All six 8× layout checks passed in that separate run, including
Desert. This does not clear Desert's failures in the diagnostic series.
The older validation summary lacked the newer layer activation wording.
Results on `bb177f4` do not qualify the subsequent loader changes in [NVR PR #5](https://github.com/zeromask1337/nier-vulkan-renderer/pull/5).

## Build and static checks

Clean DevBench implementation `9635f25280860f3c631086e9aadebdde2771e7d3`
used Blood 0.0.24. All commands below exited 0 on the Mac. Lint emitted
advisories. The uncached release suites ran 311 CLI and 28 companion tests.
The FX host ran 13 tests. Static checks against the pinned Steam image
covered 28 CPU sites and guards and 25 resource guards. The Wine fixture
exercised the peer check and wrote 250,001 rows. For reproduction, set
`GAME_EXE` to the pinned executable and `WINE_BIN` to Wine.

```bash
export BLOOD_TOOLCHAIN=0.0.24
export DEVBENCH_TEST_CPU_IMAGE="$GAME_EXE"
export DEVBENCH_TEST_WINE="$WINE_BIN"
blood check && blood lint
BLOOD_NO_VERDICT_CACHE=1 blood test --release
(cd companion/core && blood check && blood lint && BLOOD_NO_VERDICT_CACHE=1 blood test --release)
./build.sh --cli-only
./tests/offline.sh
./companion/build.sh --check
python3 tests/fx-host.py
./build.sh --target linux-arm64
python3 companion/tests/rt_sites.py "$GAME_EXE"
x86_64-w64-mingw32-g++ -std=c++17 -fsyntax-only companion/tests/rt_abi.cpp
```

The independent Gemini 4 Neon source and disassembly review approved
the corrected peer-suspension logic and the integrated code. The Mac
cross-build and FX bundle used companion SHA-256
`b28328dc3ec4c3726f7aa1e5a68faacf117bb8a8adf6952d331a5d9a78034e30`.
The Oasis build of the same source produced
`0a46f75ce89644ab5225fc1b6834129080bcee29a7a0f043582ca7c445ada152`.
A second independent Neon review checked the exact Oasis PE disassembly
and approved its call boundaries, Win64 calling conventions, thread
guards and balanced COM probes.
