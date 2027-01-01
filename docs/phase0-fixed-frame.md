# Phase 0 renderer qualification on matched inputs

The [inactive host](https://github.com/zeromask1337/nier-vulkan-renderer/pull/5)
met the **±0.3% throughput target in all 12 recorded views**. The
geometric mean changed by **−0.042%**. Individual changes ranged from
**−0.125%** to **+0.034%**. All 96 PNGs matched their corresponding
independent v3.3 reconstructions byte for byte.
The [Desert shader fix](https://github.com/zeromask1337/nier-vulkan-renderer/pull/6)
removed the observed sample-shading violations with no image change
in either recorded Desert view.

These tests answer what the renderer produces given the same input.
They do not measure continuous camera motion, simulation cost or
flicker. The [live results](phase0-followup.md#comparing-the-host) remain
the source for gameplay FPS. Use the [six-zone baseline](phase0-baseline.md)
and [CPU and GPU profiles](phase0-live.md) to choose engine work.

## What changed in the experiment

The [earlier live experiment](phase0-followup.md#host-only-result) timed
80 qualified intervals. Its equal-view geometric mean met the ±0.3%
target at −0.132%. Five of ten views fell outside that band. Even a
repeat on the same renderer could fail the image comparison. For example,
two Desert visits on unchanged v3.3 differed by **12.114%** of pixels at
the original RGB tolerance. Holding enemy behavior leaves player animation
and effects running.

The [fixed-frame diagnostic](frame-replay.md) isolates the renderer. The
game produced its commands and reference image once per view on clean
NVR v3.3. We used one still and one sample requested 37.5% into a
six-second orbit at each location. A sample is a fixed pose taken during
motion. Forest Kingdom remains a combat stress location for live timing.
We can include it here because the renderer receives the same inputs on
every visit.

Each comparison starts eight processes in two A/B/B/A blocks. Each process
requests a 15-second warm-up at the first view. Each recorded frame is then
rendered repeatedly for a 12-second timing window. Resource resets are
included equally in both arms. Profiling, readback and RGB comparisons
run outside those windows. The GPU guard remains active throughout
timing and profiling. We compare equal-view geometric means and apply the
same ±0.3% cutoff to each **host** delta. The shader change has its own
pair so its cost cannot be attributed to the loader. The deltas describe
four visits per arm at the selected poses. They do not establish an
equivalence bound for other scenes.

No crop, hand-selected mask or altered threshold is used. Each view
contributes four baseline PNGs and four candidate PNGs, all 2560×1440.
We also compare the first two baseline visits with the last two. The
full-frame limits are two levels per RGB channel, 0.1% changed pixels
and 20% variable pixels. We separately check hashes over the entire PNG
files, including those pixels that the tolerance test would ignore.

The [command ledger](phase0-fixed-frame-evidence.tsv) lists full commands,
source revisions, local changes, output paths and verification exits.
Both arms share a recording ID. Every accepted A/B/B/A receipt was
verified separately for each source and staged build. Private recordings
and images stay on Oasis.

## Reconstruction against the game

The six-zone recording `stable-frames` bound 12 command streams and 12
RGB references to DevBench evidence
`56c7b272f3d3bed771f01f8d2589dc983853b27e06598ccef801906649475eca`.
All 12 diagnostic bursts were valid. A separate clean v3.3 replay,
`stable-reconstruction`, used `--profile-draws --capture` and verified as
`f0ace759b459941ef1582c70b788b87a95fd1e74d1203c8a3e9f1466aafb0faa`.
The original reference came from D3D11 before Present. The second image
came from a fresh process through DevBench's Vulkan capture layer.

All 12 `diff --metrics-only` comparisons met the original tolerance and
agreed with the separately recomputed `frame_reference` counts. A pixel
counts when any RGB channel differs by more than two levels. The largest
affected area was **7 of 3,686,400 pixels** at Abandoned Factory, or
**0.000190%** of the frame. No channel difference exceeded five levels.
See the ledger's `stable-reconstruction-fidelity-*` receipts.

| Source view | Pose | Pixels above tolerance | Largest channel difference |
| --- | --- | ---: | ---: |
| Amusement Park | Still | 0 | 2 |
| Amusement Park | Orbit sample | 2 | 5 |
| City Ruins Center | Still | 0 | 2 |
| City Ruins Center | Orbit sample | 0 | 1 |
| Flooded City | Still | 0 | 2 |
| Flooded City | Orbit sample | 0 | 1 |
| Desert Center | Still | 0 | 2 |
| Desert Center | Orbit sample | 0 | 2 |
| Abandoned Factory | Still | 0 | 2 |
| Abandoned Factory | Orbit sample | 7 | 4 |
| Forest Kingdom | Still | 0 | 1 |
| Forest Kingdom | Orbit sample | 0 | 2 |

## Host only

A is clean v3.3 (`33d487a`). B is the same renderer with the read-only
optimizer host (`f40cc69`). Both use the original shaders. Each of the
four host launches verified the Steam image, the state flush entry
and its caller. No patch was enabled.

**All 12 views were within ±0.3%.** Geometric mean throughput changed from 91.324 to 91.286 FPS (-0.042%). Pooled throughput changed by -0.041%. Mean P99 changed by -0.017 ms.

| Zone | Pose | A FPS | B FPS | Change | P99 change, ms | Within ±0.3% |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| Amusement Park | Still | 99.953 | 99.828 | -0.125% | +0.075 | Yes |
| Amusement Park | Orbit sample | 95.332 | 95.322 | -0.011% | -0.011 | Yes |
| City Ruins Center | Still | 90.070 | 90.073 | +0.004% | +0.087 | Yes |
| City Ruins Center | Orbit sample | 104.926 | 104.846 | -0.076% | +0.157 | Yes |
| Flooded City | Still | 75.464 | 75.422 | -0.055% | -0.110 | Yes |
| Flooded City | Orbit sample | 85.261 | 85.232 | -0.033% | +0.041 | Yes |
| Desert Center | Still | 91.627 | 91.582 | -0.048% | -0.025 | Yes |
| Desert Center | Orbit sample | 104.969 | 104.968 | -0.001% | -0.056 | Yes |
| Abandoned Factory | Still | 78.003 | 77.949 | -0.069% | -0.053 | Yes |
| Abandoned Factory | Orbit sample | 97.636 | 97.587 | -0.051% | -0.123 | Yes |
| Forest Kingdom | Still | 75.995 | 75.941 | -0.071% | -0.194 | Yes |
| Forest Kingdom | Orbit sample | 104.337 | 104.373 | +0.034% | +0.009 | Yes |

DevBench evidence `f34d1fff5c5b7be7490f392facd96d2e2b4ea3b9728c3a51dc941c41a93c89ce` verified for both builds. Strict comparison `3cdc676610a3e45a5b6c77ab1fb2025edd7afcf17cd8403e7707794220e15d06`.

The GPU guard discarded five attempts, including two that required three
clean probes before retry. It accepted 96 timing windows and 96 profiler
bursts. Each arm still showed the same 96 Desert sample-shading
violations in the uncorrected shaders. The next comparison isolates
the shader change.

All eight sessions passed the protected-file checks. Absolute replay FPS
includes the time to restore input resources between repetitions. It is
unsuitable for estimating gameplay FPS or comparing against the earlier
prototype without resets.

## Desert controls

### Shader change alone

A is v3.3. B is `8aba40a`. Neither includes the optimizer host.

**Both views were within ±0.3%.** Geometric mean throughput changed from 98.182 to 98.211 FPS (+0.030%). Pooled throughput changed by +0.027%. Mean P99 changed by -0.146 ms.

| Zone | Pose | A FPS | B FPS | Change | P99 change, ms | Within ±0.3% |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| Desert Center | Still | 91.676 | 91.728 | +0.056% | -0.248 | Yes |
| Desert Center | Orbit sample | 105.150 | 105.153 | +0.003% | -0.043 | Yes |

DevBench evidence `9c398f76f34f5463d5246543860be81cadf3dc854331263b27959afa122877b7` verified for both builds. Strict comparison `2ad5aba3f1846cb952df42d7a42fa1acaa33d4a5175e461396ac235683d2f145`.

The original build recorded **96 violations** in 43,969 eligible
draws. The corrected build recorded **zero violations and zero unknowns**
in 44,064 eligible draws. All eight corrected bursts passed
`analyze profile --require-layout 8,8,8 --require-color-extent 2560,1440`.
The first shader comparison was discarded in full after a competing GPU
client appeared. The replacement used identical arguments and fresh output.

### Host with the shader change on both sides

A is `8aba40a`. B is the integration tree `71d9433`.

**Both views were within ±0.3%.** Geometric mean throughput changed from 98.271 to 98.223 FPS (-0.049%). Pooled throughput changed by -0.045%. Mean P99 changed by +0.103 ms.

| Zone | Pose | A FPS | B FPS | Change | P99 change, ms | Within ±0.3% |
| --- | --- | ---: | ---: | ---: | ---: | --- |
| Desert Center | Still | 91.773 | 91.680 | -0.101% | +0.281 | Yes |
| Desert Center | Orbit sample | 105.229 | 105.232 | +0.003% | -0.075 | Yes |

DevBench evidence `31d1fda246f5aff2ecccd680fbae458296d5b5e000ff6b186352d770bc330dcd` verified for both builds. Strict comparison `6abe8d07d3f22ee6ed78f9fbcd747f12e60cd7c516eb44ff7be106d48f63dd9c`.

The guard discarded one attempt and required three clean probes before
restarting it. All 16 bursts passed the strict layout check. There were
88,128 eligible draws across both builds, with zero sample-shading
violations or unknowns.
Both Desert comparisons used `--profile-draws`. See ledger entries
`stable-shader2-samples-*` and `stable-both-samples-*`.

## Full-frame checks

All 128 PNGs across the three comparisons had the same SHA-256 as the
independent v3.3 reconstruction for the corresponding pose. The nine
pixels above tolerance across the two orbit samples differed from the
game by the same amount on all builds tested at those poses. Comparisons
between visits and between builds found zero variable pixels and zero
changed pixels.

| Pair | PNGs | Candidate checks | Same-build checks | Failed | Inconclusive |
| --- | ---: | ---: | ---: | ---: | ---: |
| v3.3 and host | 96 | 48 | 24 | 0 | 0 |
| v3.3 and shader fix | 16 | 8 | 4 | 0 | 0 |
| Shader fix and combined build | 16 | 8 | 4 | 0 | 0 |

The ledger uses `stable-host`, `stable-shader2` and `stable-both`
for the three experiments. The `-visual-` entries compare builds and
the `-control-` entries compare independent visits on A. The test
keeps every pose and every visit of each accepted run.

## Controls, validation and exclusions

The [build table](phase0-followup.md#builds-and-controls) identifies the
four clean NVR revisions. The GPU tests, NVIDIA requirement, patched DXVK
tests and SPIR-V replay ran on all four. All four builds used `--dxvk`.
The `prior-*` rows are fresh verifications of the earlier receipts.
Core Checks and Synchronization were active on the host-only and combined
builds across six zones, with zero validation errors in each live run.
Validation was off during timing. This new diagnostic is Linux NVIDIA only.
The [FX controls](phase0-followup.md#com-ownership-and-the-ao-control)
are separate measurements on Apple Silicon.

DevBench ran on the GTX 980 Ti on Oasis at native 2560×1440 with 8× MSAA.
Both arms used `NIER_FSR_MENU=0`. Otherwise the launcher's optional FSR
menu edit changes the private copy of the game executable. A host that
refuses that image is an invalid no-op comparison. Successful host
launches had the exact Steam SHA-256, both instruction checks matched,
and zero optimizations were requested or active.

For each run a private archive at the canonical DevBench path kept the
existing Oasis checkout and its unrelated local edits intact. The verifier
path in the ledger identifies the launcher that binds the archive and
recording storage at the same paths. Neither Steam's installation nor
personal saves were edited. The ledger contains 60 commands for the
final fixed-input tests. They all exited 0 and verified successfully.
Another 12 receipts cover earlier live validation and builds. The
remaining entries document development runs and exclusions.

### Which runs count

- The final measurements use DevBench `9effb62`. The two Win64 adapters
  are archived by digest with the recording receipt. Every timed
  process uses the same D3D11 adapter. Host and shader runs are separate.
- A preliminary comparison, `native-host`, had **12 of 12** deltas
  within the band (−0.028% geometric mean) and identical image hashes.
  It preceded the change that restores mutable resource contents between
  repetitions. Its 96 windows remain separate from the final comparison.
- `fixed-host-2` had a successful receipt on an older harness but the
  host rejected the modified image. All of its results are excluded.
  The ledger preserves the original verifier exits of `0,0`.
  Repeating both verification commands with the `stable-host` verifier
  at `9effb62` returned `1,1`. Each rejected the missing host
  confirmation on the original Steam image.
- The first recorder missed writes across Present. The first player
  tried to poll queries from an earlier frame. An early probe counted
  the game as a competing process before the readiness handshake.
  Subsequent GPU guard failures include unrelated desktop activity.
  The ledger preserves failed commands and their failed verification
  exits. No interval from a rejected command contributes to these results.

### Engineering checks

Blood 0.0.24 passed check and lint with advisory messages. Uncached
release tests passed in the CLI (331), companion (33) and Vulkan layer
(37). The CLI-only and Linux ARM64 builds, offline suite, FX host tests,
synthetic Vulkan loader fixture, companion checks, stock image guards,
MinGW signature checks and three isolated Win64 replay fixtures passed.
The extra mip clamp test at `3a340f7` changes only test sources.

Gemini 4 Neon independently rechecked the Blood timing and evidence
paths, the COM and loader changes, and the compiled Win64 adapters.
The final review of `9effb62` cleared the buffer and depth backup
descriptors and LOD state handling. Neon also reviewed the exact
Linux-built DLLs from the Oasis receipt archive.

| Artifact | SHA-256 |
| --- | --- |
| Oasis replay D3D11 | `42d94006e54612b86274374e243ea0083a5fc3726c34f35d7a312b94ecdaa1b3` |
| Oasis recording DXGI | `81e55111c3d725d85dd9f66f5dbd6b2b69d2f1c116b1dd695d9f69bab01a96d7` |
| Reviewed Mac build of D3D11 | `1e583d3ac5471bb28c9e0f04553f621623aa6e9136f9a5c32f71cf1b200103b2` |
| Reviewed Mac build of DXGI | `5791bd48fca02299f48b915ca1a09f76df2cc76a09bc5ce91e59d9afc3c727f6` |
