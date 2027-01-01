# Phase 0 follow-up on Oasis and Apple Silicon

The [six-zone baseline](phase0-baseline.md) and [original measurements](phase0-live.md)
describe the unmodified renderer and the initial host test. This follow-up
keeps those captures intact. The [command ledger](phase0-followup-evidence.tsv)
lists full DevBench evidence IDs, arguments, source state, result paths and
verification exits. Labels in this report refer to that ledger.

The [strict host comparison](#host-only-result) met the aggregate
FPS target with all 80 windows qualified. Five views were outside
the band individually. A [longer check](#longer-windows-in-the-three-most-variable-zones)
on three zones with the shader fix on both sides measured +1.824%,
outside that band. [Image checks](#image-checks) include failed
and inconclusive results even when the code was unchanged.

The [matched-input experiment](phase0-fixed-frame.md) isolates the renderer
from that variation. Every recorded view met the ±0.3% host target.
All 128 PNGs across the host, Desert shader and combined tests matched
their corresponding independent v3.3 reconstruction byte for byte.
The tests below retain their original live conditions and verdicts.

## Builds and controls

| Clean renderer | Purpose | Staged name |
| --- | --- | --- |
| [33d487a](https://github.com/zeromask1337/nier-vulkan-renderer/commit/33d487a1ff802cc3817ca42c07b11e7b59956ed7) | Unmodified NVR v3.3 | `p0-33d487a-20261231-142007` |
| [f40cc69](https://github.com/zeromask1337/nier-vulkan-renderer/pull/5) | Read-only optimizer host | `host-f40cc69-20261231-181956` |
| [8aba40a](https://github.com/zeromask1337/nier-vulkan-renderer/pull/6) | Desert shader fix | `p0-a-8aba40a-20261231-202544` |
| `71d9433` | Both changes, integration test only | `p0-b-71d9433-20261231-2027` |

The isolated integration commit has parents `f40cc69` and `8aba40a`.
Combining those two parents without other changes yields Git tree
`6a983c9c3a538ed9c1414be85d3027a07c76587c`. Neither project default
branch changed. The host and the shader change can be reviewed independently.

The GTX 980 Ti test of each build included `test-nvr --gpu --require-nvidia
--dxvk --spirv-replay`. The two original revisions replayed seven
captured modules from session `795e32fc37164b71a7318b91d31dde40`.
The two corrected revisions replayed eight Desert modules from
`5ffac659db234f68803db0ee69d049e6`, including the first-use readers and
the cutout. The test receipts bind the module digests. Private binaries,
screenshots, game data and saves stay off the public branches.
Both corrected stages used `build-nvr --dxvk` and the named
`blood-workflows` DXVK cache.

## Native 8× MSAA

Two mechanisms explained the Desert failures. The old layer lacked the
dynamic raster sample count for two R26 draws. [Recording the Vulkan
setter](sample-coverage.md#dynamic-raster-sample-counts) showed that
**both draws really were sample-shaded**. On a fresh v3.3 capture the
strict audit failed with 26 violations and no unknowns. The other 24
violations were the same R32 cutout, once per frame.

The shader fix requests a complete pipeline on first use for those
three vertex/fragment combinations in the matching 8× HDR layout. The
cutout also requires the observed vertex program and attachment formats
before conversion. Its discard and coverage logic remain in place.
The profiler still rejects unknown state and sample shading.

| Desert capture | Draws touching 8× | Target matches | Violations | Unknowns |
| --- | ---: | ---: | ---: | ---: |
| `orig-native` | 6,713 | Strict check failed | 26 | 0 |
| `fixed-native` | 6,663 | 4,284 | 0 | 0 |
| `paired-native` | 6,632 | 4,216 | 0 | 0 |
| `paired-vvl` | 7,210 | 4,917 | 0 | 0 |

Each burst covers 24 frames. “Target matches” counts draws with 8×
raster, first color and depth samples and a 2560×1440 color extent.
Other passes can use smaller targets. The two corrected CPU-profiled
bursts each recorded 24 draws of `b88f8a501f13…` in place of
`c43c65f91c94…`. The first-use R26 modules `fa96f1f1f6b2…` and
`015453ef095c…` disappeared. The two expected steady-state reader
variants `a90965c9e451…` and `3c941e7b1639…` were present.

All **18 strict profile checks** across the six zones passed on the two
corrected builds and the combined validation run. DevBench counted
75,333, 75,028 and 77,809 draws touching 8× respectively. Each check used
`analyze profile --require-layout 8,8,8 --require-color-extent 2560,1440`.
The original failing receipt remains in the ledger beside a separately
verified unrestricted analysis of that same burst.

## Startup and Vulkan validation

On the combined tree, `vvl --profile-draws` covered all six locations.
The startup log confirmed both **Core Checks** and **Synchronization**.
DevBench reported zero matching errors and verified protected paths.
The host matched the stock file hash, the flusher at `0x2554F0` and
its caller at `0x255F4D`. No optimization was requested or enabled.

The combined CPU diagnostic exercised a different path. With
`--cpu-slices`, the [companion](re-offsets.md) deliberately redirects
the call at `0x255F4D` for timing. The host matched the image and the
flusher but reported `site_mismatch` on that caller and installed zero
patches. This is the intended response to changed code. Use the run
without CPU interception for the positive startup check.

## COM ownership and the AO control

The [depth-copy path](rt-telemetry.md) obtains two public resource
references, passes both textures to the copy and returns a Boolean
without releasing either result. The new recorder tags each observed
resource with private data, verifies the tag and measures public counts
with a balanced probe. It holds no COM pointer between callbacks.

| Recording | CPU ticks | Copies | Distinct objects | Increase per object after the first observation |
| --- | ---: | ---: | ---: | ---: |
| Oasis v3.3 | 6,032 | 17,708 | 2 | 17,707 |
| Oasis shader fix | 5,996 | 17,615 | 2 | 17,614 |
| Oasis combined | 5,721 | 17,371 | 2 | 17,370 |
| Mac FX stock with AO | 1,341 | 3,524 | 2 | 3,523 |
| Mac FX stock without AO | 1,452 | 0 | 0 | No copies |

On v3.3 the public count after each probe rose from 2 to 17,709 on
**each of the same two resources**. Every successive observation rose
by exactly one, with no gaps, aliasing or unbalanced probes. This
distinguishes retained references on existing resources from repeated
texture creation. A reference is not an allocation. These observations
cannot establish a process-wide leak in bytes or what happens after
the last copy. The `net_leak` field stays null. Phase 0 preserves game
ownership and does not inject compensating releases.

The Mac on/off pair used separate disposable FX clones, the same three
views, 2560×1440, AA off, `--profile-only --profile-draws --cpu-slices`
and `--fx-ao on` or `--fx-ao off`. Both sweeps and both `analyze cpu`
receipts verified. The five sweeps in this table recorded all CPU
ticks with zero dropped or missing rows. The FX control links the
observed copies to AO under these settings.

| Mac FX view | AO-on draws | Mean AO ms/frame | AO-off draws |
| --- | ---: | ---: | ---: |
| Flooded City | 120 | 3.274 | 0 |
| Amusement Park | 120 | 3.407 | 0 |
| Desert Center | 120 | 4.347 | 0 |

Every sampled AO-on frame in this pair contained the full sequence
of depth copy, main pass, two blurs and upsample. All four fragment
identities matched the [stock reference](gpu-pass-identity.md#ambient-occlusion).
The off control contained none. These diagnostic times are exploratory.
The [earlier run without CPU probes](phase0-live.md#fx-ambient-occlusion)
records the separate timing distribution and its irregular Park frames.
The explicit control avoids changing the default menu workaround.

## Comparing the host

The performance experiment compares clean v3.3 against the host-only
change. The Desert fix is absent from both arms. The identical
[enemy hold](scene-quality.md#controlling-enemy-behavior) in both arms
suppresses the native behavior decision while the player is pinned.
The runner waits for six consecutive observations, checks both boundaries
of every FPS interval and requires a stop on every intervening simulation
tick. A missed tick or a new pin epoch fails the interval. This workload
differs from normal active gameplay.

The main run uses two A/B/B/A blocks, each with four fresh sessions.
Each session visits Amusement Park, City Ruins Center, Flooded City,
Desert Center and Abandoned Factory in that order. Both still and
360-degree orbit are timed for six seconds after a 15-second session
warm-up. Each still capture is taken outside the timing window.
`--strict-scene` rejects a flagged run. No rows are selected by FPS.
The original aggregate target is ±0.3% on the equal-view geometric mean.
Individual deltas and tail latency are reported separately.

Forest Kingdom is a separate stress test. Its restart can trigger
scripted combat even with ordinary behavior stopped. The catalog still
rejects this location for strict timing. No Forest row contributes to
the main comparison. A separate Desert-only test compares v3.3 against
the shader change without the host, using identical settings on both arms.

### Host-only result

**All 80 timing windows passed strict scene checks.** All eight
sessions verified protected paths and completed the warm-up. Four
host starts verified both stock sites with zero active patches.
The `held-host` receipt verified against each clean source and build.
`held-host-comparison` independently recomputed the comparison with
`compare --strict --json`.

The equal-view geometric mean went from **148.413 to 148.217 FPS**
(−0.132%). Pooled FPS changed by −0.057%. Mean P99 frame time rose
by 0.087 ms. The aggregate target passed. Five of ten views fell
inside the band individually. Each sign below compares the corresponding
visits in order. A plus means B ran faster. Every view changed sign
across the four visits.

| Zone | Motion | A FPS | B FPS | Change | P99 Δ ms | B faster by visit |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| Amusement Park | Still | 185.621 | 185.294 | -0.176% | -0.044 | `+--+` |
| Amusement Park | Orbit | 172.611 | 172.479 | -0.076% | +0.148 | `+--+` |
| City Ruins Center | Still | 153.439 | 153.095 | -0.224% | +0.011 | `-+--` |
| City Ruins Center | Orbit | 171.487 | 171.430 | -0.033% | +0.071 | `-+-+` |
| Flooded City | Still | 112.041 | 109.157 | -2.574% | +0.276 | `-+--` |
| Flooded City | Orbit | 136.990 | 136.413 | -0.422% | +0.385 | `--++` |
| Desert Center | Still | 157.260 | 158.854 | +1.014% | +0.004 | `-+++` |
| Desert Center | Orbit | 157.272 | 157.465 | +0.123% | +0.011 | `-++-` |
| Abandoned Factory | Still | 115.532 | 114.882 | -0.562% | +0.100 | `+-+-` |
| Abandoned Factory | Orbit | 140.223 | 142.561 | +1.667% | -0.089 | `+-+-` |

Flooded City still was the largest slowdown. The four baseline visits
ranged from 103.46 to 116.13 FPS and the four host visits from 105.43
to 114.26. The separate GPU bursts showed +0.689 ms overall and
+0.673 ms in R32 effects. The leading R32 fragment program
`d23ca03f9f91…` averaged 1.254 ms in A and 1.825 ms in B.
These bursts took place after the FPS windows. They show variation in
effects work, but cannot establish what caused the slowdown. Holding behavior
does not synchronize effects, spawn counts or particle phases.

### Forest stress test and shader control

The Forest run used a single A/B/B/A block with six-second windows
and the same host pair. All eight intervals had a confirmed hold. The catalog
flagged all eight for combat risk, so the geometric mean change
of +0.222% remains exploratory. Still changed by +0.240% and orbit
by +0.204%.

The separate Desert run compared v3.3 with the shader change alone.
All eight six-second windows passed strict scene checks. Geometric
mean FPS moved from 147.968 to 147.635 (−0.225%). Still changed by
−0.340% and orbit by −0.110%. Both views changed sign across visits.
This isolates the timing of the shader change from host startup.

### Longer windows in the three most variable zones

The six-second tests left the largest swings in Flooded City, Desert
and Factory. For a separate check, both arms used the shader fix.
A was `8aba40a` and B was the combined build `71d9433`. Both ran the
same settings as the host test with one A/B/B/A block and 24-second
windows. All 24 qualified. Both host sessions matched both sites with
zero active patches. Each source and build verified against the
`combined-long` receipt.

Geometric mean FPS went from 133.960 to 136.403 (+1.824%). Pooled FPS
changed by +1.528% and mean P99 frame time by −0.149 ms. **This result
is outside the ±0.3% band.** The different builds, zone selection and
duration prevent pooling this test with the main result.

| Zone | Motion | A FPS | B FPS | Change | P99 Δ ms | B faster by visit |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| Flooded City | Still | 108.377 | 116.895 | +7.860% | -0.712 | `++` |
| Flooded City | Orbit | 136.941 | 138.091 | +0.840% | -0.230 | `++` |
| Desert Center | Still | 141.516 | 142.404 | +0.627% | +0.027 | `++` |
| Desert Center | Orbit | 164.941 | 164.533 | -0.248% | +0.376 | `-+` |
| Abandoned Factory | Still | 116.357 | 119.622 | +2.806% | -0.216 | `++` |
| Abandoned Factory | Orbit | 143.371 | 142.365 | -0.702% | -0.140 | `-+` |

Both Flooded City views and both Factory views changed direction
relative to the main test. Flooded City still moved from −2.574%
to +7.860%. In this check, the post-window GPU burst took 0.294 ms
less in B, of which 0.247 ms came from R32 effects. The reversal
argues against interpreting either result as a stable per-view gain
or loss. These tests establish neither per-view equivalence nor a
repeatable speedup from loading the host.

## Image checks

DevBench captured a single still per zone per visit. Orbit timings do
not provide moving-camera image coverage. Each PNG was bound by the
benchmark receipt and rechecked by the corresponding `visual-regression`
receipt. All checks kept the default tolerance of 2 RGB levels, the
0.1% changed-pixel limit and the 20% baseline variability limit.
A completed command can return exit 0 with a failing or inconclusive
image verdict.

The primary check uses four v3.3 references (A) and evaluates all four
host stills (B). The two control columns use only the first block’s two A
references, then test the second block’s two A or two B visits. Each
range is the percentage of pixels beyond that baseline and tolerance.
The two controls share exactly the same reference images.

| View | Primary baseline variable | Host change, four references | A vs A, two references | B vs A, two references |
| --- | ---: | ---: | ---: | ---: |
| Amusement Park | 62.43% | 3.040–19.067% | 7.597–12.041% | 9.258–25.694% |
| City Ruins Center | 31.56% | 2.441–6.835% | 8.182–13.343% | 7.880–12.260% |
| Flooded City | 81.71% | 4.379–47.334% | 19.970–22.314% | 14.103–34.562% |
| Desert Center | 8.21% | 0.063–0.155% | 0.801–2.140% | 0.645–0.650% |
| Abandoned Factory | 52.74% | 2.457–9.546% | 19.743–23.789% | 20.916–21.917% |

Four views were inconclusive because the baseline itself varied too
much. In Desert, two primary host captures passed and two failed.
The smaller matched control also failed both repeat visits of unchanged
v3.3, as well as both host visits. Forest was inconclusive in its
separate stress run. The data cannot establish full-frame visual parity
or attribute all the variation to a renderer change.

The two **shader-only Desert captures failed** at 4.318% and 10.003%
changed pixels. The difference maps show shifted character poses,
weapons and their effects even at the same camera pose. The hold
controls enemy behavior and leaves these animations running. The
larger differences justify separate review before shipping the shader
change. The MSAA result alone cannot settle image quality.

The longer run also failed both Desert frames (6.427% and 9.722%),
even though both builds used the shader fix. Flooded City and Factory
were inconclusive in that run.

### Checking the Desert differences

For a direct comparison, `diff --metrics-only` compared the first v3.3
image from the shader test with each later image. The original
`visual-regression` receipt verified the digests of all four PNGs before
and after these comparisons. The columns count pixels with any channel
over the indicated difference from the first image. They do not use
the range across repeat visits.

| Visit | Renderer | RGB mean absolute error | Over 2 | Over 8 |
| --- | --- | ---: | ---: | ---: |
| 2 | Shader fix | 2.519 | 16.793% | 6.601% |
| 3 | Shader fix | 1.928 | 8.787% | 4.426% |
| 4 | v3.3 repeat | 2.466 | 12.114% | 5.938% |

A second check kept the full-frame verdict and divided the image into
four columns and three rows of 640×480 pixels. DevBench counted every
pixel. The regional totals exactly matched the original full-frame
counts. The first Desert comparison showed a difference above the
characters in the third tile of the top row (x 1280–1919, y 0–479).
The shader-only changes there were 7.965% and 7.777%, compared with
0.002% and 0.005% on the earlier v3.3 repeats. The camera and hold
were the same, but the earlier controls used a longer route.

### Reversing the Desert build order

The `desert-reverse` run used the same Desert-only route, settings and
thresholds as `shader-change`, with the shader fix in the outer visits
and v3.3 in the inner visits. All eight timing windows qualified. This
time v3.3 was 0.735% faster than the shader fix (146.133 FPS with the
fix, 147.208 FPS on v3.3). The first run favored v3.3 by a smaller
amount. Neither run included the host.

To check the upper tile, each pair of first-run references was also
tested against both pairs from the reversed run. The two percentages
in a cell correspond to the two candidate visits. All full-frame
checks below failed at the original 0.1% limit.

| First-run references | Reverse-run candidates | Full-frame change | Upper tile change |
| --- | --- | ---: | ---: |
| v3.3 | v3.3 | 9.425%, 4.568% | 9.829%, 0.001% |
| v3.3 | Shader fix | 5.508%, 10.311% | 6.672%, 8.676% |
| Shader fix | Shader fix | 5.848%, 4.871% | 0.008%, 0.002% |
| Shader fix | v3.3 | 4.844%, 6.903% | 0.009%, 8.290% |

The reverse run alone changed 5.729% and 4.441% of the frame. The
upper tile changed 0.008% and 7.475%. Comparing all four visits per
build in both directions made the full frame inconclusive. The v3.3
reference set varied across 20.072% of the frame and the corrected set
across 20.325%. Other regions still failed, so both regional reports
have a failing overall verdict.

The upper tile itself varied by 12.810% across the four v3.3 visits and
0.033% across the four shader-fix visits. All four corrected tiles passed the
0.1% changed-pixel check against v3.3. In the reverse direction, three
v3.3 tiles failed. A v3.3 repeat alone can reproduce the difference. These
controls cannot exclude a change in the effect, its timing or its
visibility. Keep the shader change in draft until identical scene
inputs can be compared. The original failures remain in the ledger.

## Reproducing the checks

Set `DB="$HOME/Projects/nier-devbench/bin/devbench"` and prefix the
[ledger](phase0-followup-evidence.tsv) arguments with `"$DB"`.
Use a fresh name and output directory for new work. Verification uses
the original staged names, paths and source states. Each ID identifies
`$HOME/.local/state/nier-devbench/evidence/<ID>.json` on the listed
machine. Each A/B/B/A receipt is checked twice, once against each
source and build. The ledger contains
only references and hashes for private inputs. Shader replays and visual
comparisons need those files on their original host.

On Oasis, each clean DevBench revision ran through a private mount at
the canonical path. The existing checkout and its unrelated local edits
were left intact. The original replay and build harness was `9635f25`.
The first held sweep used `4059ee2`. The new v3.3 diagnostic used
`74dc7ee`. The corrected sweeps, validation and controlled benchmarks
used `812e0e9`. On the Mac, `DB=/Users/flippy/Development/nier-devbench/bin/devbench`
temporarily resolved to the checkout under test. The additional FX pair used `74dc7ee`.
All sessions used disposable copies. No Steam installation or personal
save was edited.

The integrated source at `812e0e9` passed Blood 0.0.24 check and lint
with advisory messages. Uncached release tests passed in the CLI
(321), companion (33) and Vulkan layer (37). The CLI-only and Linux
ARM64 builds, offline suite, 13 FX host tests, synthetic Vulkan loader
fixture, MinGW signature checks and Wine callback fixtures passed.
Static checks matched the stock image at all seven hold guards and
25 RT/DDS/depth guards. Gemini 4 Neon independently reviewed the FX
controls, renderer change, Vulkan and capture logic, integrated companion
and the actual Win64 disassembly on both build hosts.

| Companion build | SHA-256 |
| --- | --- |
| Mac and FX | `cb917847a49317ce6215b62c1b3f10856f0930202ebceb6b07d0436b0afccba8` |
| Oasis | `6a7ecd4a682902a6fa3954214a8fd1429fb3b54f4aa796648e52477bff847d4a` |

The ledger contains 134 distinct successful commands and seven
rejections. Thirteen IDs also appear in the earlier ledgers. All five
A/B/B/A commands passed verification on both arms. A successful
`visual-regression` receipt proves that DevBench completed the check
and the inputs still match. It leaves the image verdict unchanged.

The first held smoke run lacked the desktop audio session. The repeat
ran through the user service manager. Two preliminary renderer tests
hit a busy lock and a fixture
with the wrong expected sampler count. Neither passed verification.
Two later precommit runs could no longer verify against the committed
source and are excluded from the passing results. The clean GPU,
DXVK and replay tests supersede them. The original strict sample
failures remain failures on the original shader path.
