# Phase 1 engine measurements

[How to reproduce the runs](engine-trials.md) · [Evidence ledger](phase1-evidence.tsv) · [Instruction map](phase0-baseline.md) · [Ownership trace](rt-telemetry.md)

## Decision

**Keep the new Phase 1 options off by default.** The one new
opt-in fix, `NVR_OPT_DEPTH_COPY=1`, balances both acquired resource
references. It removed a repeatable reference leak in a ten-minute
live trial. The strict timing blocks found no dependable FPS gain, the
locked-camera captures could not establish parity, and stock Vulkan
validation was already reporting errors. The evidence supports a guarded
ownership fix for further testing. It does not support a default change.

| Item | Disposition | Key result |
| --- | --- | --- |
| Dirty ranges, shader stages and topology | Leave the DXVK experiment out | Strict native −0.669%, Quality +0.385%. Forest was exploratory. |
| Far cadence and small casters | Keep existing NVR reuse | Upstream omission loses fallback draws. No conservative receiver bound was proved. |
| Force mask, camera and strings | Leave unchanged | Little exclusive CPU time at these particular sites. Earlier reads, query effects and invalidation remain unproven. |
| Depth-copy COM ownership | Opt-in only | 118,784 copies reached with stable sampled public counts. |
| Limiter | Leave unchanged | No spin-loop samples in the profiled views. Deadline accuracy remains untested. |

## Which work is still expensive

In 24-tick live windows on the unmodified v3.3 reference, serial replay
accounts for most of MainDraw. The intervals overlap. Their durations
must not be added. The sampled flush duration includes calls into D3D11
and measurement overhead. Every 64th call was timed. Counts cover every
call. The four `interval-` analyses in the ledger use the original
Phase 0 CPU inputs.

| View | Input | MainDraw ms per call | Replay ms per call | Flush calls | Sampled mean µs |
| --- | --- | ---: | ---: | ---: | ---: |
| Park | Native 8× | 3.420 | 3.264 | 90,667 | 0.276 |
| Forest | Native 8× | 4.298 | 4.070 | 89,589 | 0.419 |
| Park | Fast Quality | 3.556 | 3.394 | 90,782 | 0.281 |
| Forest | Fast Quality | 4.290 | 4.061 | 89,836 | 0.405 |

The integrated reference retains the Phase 0 host and Desert fix.
Separate ten-second samples of its game instructions used the thread
CPU clock at a period of 100,003 ns. Each cell below is the number of
instruction-pointer samples. The native camera was still. The Quality
camera orbited. Do not infer a mode speedup from the two sets.

| Code | Native Park | Native Forest | Quality Park | Quality Forest |
| --- | ---: | ---: | ---: | ---: |
| Flusher input assembly | 231 | 158 | 243 | 188 |
| Flusher shader pair | 69 | 53 | 93 | 65 |
| Flusher binding loop | 317 | 189 | 418 | 188 |
| Draw wrappers | 376 | 215 | 418 | 249 |
| Serial dispatch loop | 840 | 701 | 883 | 762 |
| Shadow caster loop | 180 | 110 | 186 | 138 |
| Matrix copy loop | 0 | 0 | 0 | 0 |
| Force field loop | 65 | 173 | 59 | 209 |
| Camera retry loop | 0 | 0 | 0 | 0 |
| Sphere dispatch | 0 | 1 | 0 | 0 |
| Shared string hash range | 153 | 128 | 181 | 199 |
| Shared intern routine | 1,286 | 962 | 1,371 | 1,431 |
| Shared intern release | 36 | 45 | 41 | 71 |
| Original depth copy | 9 | 5 | 5 | 4 |
| Limiter spin range | 0 | 0 | 0 | 0 |

All four histograms reported zero lost samples. These are exclusive
observations. The large difference from elapsed serial replay is expected
because a call into the driver or a worker wait leaves the sampled loop.
The second sampler revision includes the serial epilogue and the last
32 bytes of the sphere wrapper. Only the two Quality windows include the
extra per-caller string and shadow ranges. Zero hits cannot exclude rare
work or blocking in a callee.

A configuration mistake was detectable only by examining actual draws.
The early `quality-ref2` and `d2-quality-vvl` runs kept the native High
layout when the optional menu patch was suppressed. The two negative
`analyze profile` checks are in the ledger. Neither run counts as Quality.
With the input staged in a disposable prefix, the Park and Forest orbit
bursts matched 10,441 and 26,235 draws respectively at 1712×960 and
1/1/1. Both extra nine-point camera checks completed. Positive activation
runs never used the companion's CPU call redirects.

## State submission

Only the VS and PS **shader pair** shares the dirty word. The stores at
`0x256451` and `0x256491` both write the context's `+0xb0`. Inside
`0x2554f0` the loop separately checks two stages of buffer, resource
and sampler tables. Relative to the flusher argument the dirty words
start at `+0xc0`, `+0x1b0` and `+0x3c0`. Strides are `0x78`, `0x108`
and `0x88`. The arrays begin eight bytes after each word. The seven
call sites in the corrected instruction map include non-draw work.

The separate `193214c` experiment trimmed unchanged prefixes and suffixes
on full-width writes against each stage's **current DXVK context**. It
kept the original maximum slot bookkeeping and respected shortened
constant-buffer ranges. A null can be a change. Automatic unbinding and
context resets are visible through the context itself. With pending
resolves it retained the full SRV walk because DXVK observes a resource
even when the binding compares equal. The existing per-context topology
comparison already prevents redundant application. An independent game
cache could go stale on an external state change.

The verified range counters show execution in the DXVK bridge. In
the initial Quality screen, the last periodic counter snapshot
reported 19,130,124 repeats in 19,398,656 topology calls. The VS and PS
shader setters each ran 1,736,814 times. Respectively 365,456 and 352,106
calls matched their current stage. Counts include navigation and menus
and stop at the last periodic report.

| Table | Calls | Original slots | Slots in retained ranges | Ranges beginning with a null change |
| --- | ---: | ---: | ---: | ---: |
| VS constants | 12,020,459 | 168,286,426 | 59,699,209 | 0 |
| PS constants | 10,813,810 | 151,393,340 | 37,378,277 | 29,904 |
| VS resources | 53,765 | 1,720,480 | 166,010 | 24,157 |
| PS resources | 3,677,618 | 117,683,776 | 14,630,704 | 270,427 |
| VS samplers | 0 | 0 | 0 | 0 |
| PS samplers | 766,581 | 12,265,296 | 2,159,386 | 30,231 |

Computing the ranges still examines pointers. Shorter ranges alone
do not establish a CPU or frame-rate win. The screen had no VS sampler write or
pending resolve fallback at the snapshot. The enabled strict Quality
sessions later observed 104 and 106 VS sampler calls, retaining one
slot each in total.

### Binding range decision

All four blocks compare the same experimental DXVK build with trimming
off, on, on and off. The optimizer reported zero installed game patches
throughout. A nonzero topology counter and stage counters showed that
the enabled bridge actually ran. All controls had zero recorded range
calls. The treatment includes counter overhead. These are end-to-end
measurements of the instrumented experiment. Isolated flusher savings cannot
be inferred from them.

| Mode | Scope | Change in FPS | Δ P99 ms | Last logged topology calls in B1 and B2 |
| --- | --- | ---: | ---: | ---: |
| Native 8× | Five strict zones | −0.669% | −0.053 | 52,953,088 and 54,525,952 |
| Fast Quality | Five strict zones | +0.385% | −0.236 | 71,827,456 and 71,565,312 |
| Native 8× | Forest stress | +1.932% | −0.325 | 21,495,808 and 22,020,096 |
| Fast Quality | Forest stress | +1.594% | −0.225 | 29,360,128 and 28,835,840 |

All 96 bursts passed their requested layout checks. All 48 extra camera
revolutions passed. Native failed the Factory and Desert image checks.
Quality failed City and Desert. The remaining views were inconclusive.
Park still was −1.60% native and +0.16% Quality. Factory still alone
accounted for −1.77 ms of the sum of ten Quality P99 differences, with
opposite FPS signs in the two pairs. Both Forest still pairs were positive
in each mode. The orbit pairs had opposite signs. Scripted combat
makes both Forest blocks exploratory.

Keep this change out of the product. The strict blocks showed no reliable
gain above the threshold and the live image gates did not clear. The
experiment depends on DXVK's internal binding state. Stock and FX lack
that implementation. Enabling a request bit on those platforms would
only have timed an inactive placeholder.

A separate pair of ten-second Quality still CPU diagnostics had no lost
samples. Their host markers were request-only. `analyze counters` on
the session logs recorded no range count on the off run and 24,117,248
topology calls on the enabled run. The game-side binding loop gave
388 / 326 samples in Park and 238 / 213 in Forest, off / on. Serial
dispatch gave 1,029 / 982 and 921 / 924 respectively. The estimates
exclude DXVK itself and are sensitive to frames completed per second.
They cannot isolate the cost of the trimmed code.

Both separate six-zone validation sessions had Core Checks and
Synchronization active, zero diagnostic lines and all requested layouts.
The bridge logged 4,718,592 native and 4,980,736 Quality topology calls
during these sessions. No comparable run of this experimental DXVK
path exists on stock or FX.

## Far shadows

The loop at `0x848890` uses zero-based `ebx` and tests bit
`1 << (ebx + 1)` at `0x8488c8` on one path. A global branch can bypass
that test. The loop selects a cascade at `0x7893b0`, calls `0x77c780`
and reaches the ordering table at `0x24e950`. The `0x78f6e0` loop copies
four 64-byte matrices. The call at `0x77e1eb` supplies clear flags 7.
Changing either site as if it were the per-caster enqueue could leave the
receiver sampling cleared or mismatched quadrants.

The earlier `74faefd` native NVR validation session already logged 309,166 skipped draws,
1,437 C2 hits, 2,139 C3 hits and 777 invalidations in 3,607 slice frames.
These are session totals. The bridge checks current and retained projectors,
atlas and draw validity and downstream consumers after engine submission.
Neither frame parity nor a previous accept predicts the current fallback.
No upstream cadence was installed. A conservative projected receiver
bound for all eligible rigid casters was also unavailable. Rejecting a
caster simply because its screen-space body is small can remove a visible
shadow. Stock and FX lack the paired atlas and receiver update contract.


### Existing cascade reuse

The following two diagnostic sweeps used the same `cd5108f` build and
changed only `NIER_SHADOW_SLICE`. They test the existing NVR feature.
They cannot establish an incremental engine speedup. The figures come
from the R09 draw bursts and include near and far work. They are separate
visits with different motion and visibility. Do not equate any difference
to the exact number of upstream cull candidates.

| View | Slice 0 draws/frame | Slice 2 draws/frame | Slice 0 / 2 indices per frame, millions | Slice 0 / 2 R09 ms |
| --- | ---: | ---: | ---: | ---: |
| Park still | 734 | 371 | 5.94 / 2.96 | 1.361 / 0.715 |
| Park orbit | 693 | 479 | 5.73 / 4.16 | 1.290 / 0.923 |
| Forest still | 478 | 253 | 2.84 / 1.85 | 0.887 / 0.487 |
| Forest orbit | 473 | 356 | 2.98 / 2.35 | 0.894 / 0.679 |

The disabled session recorded no slice activity. The enabled session
reported 12,851 slice frames, 5,410 C2 hits, 7,890 C3 hits, 10,590 R10
patches and 3,977 invalidations. A single frame can update both cascades.
The 5,783,703 skipped draws are a session counter, including navigation.
The submission data confirm that part of the original target is already
removed downstream. No safe additional fraction was established for
small rigid casters. No current-frame fallback can reconstruct an enqueue
that the engine omitted without retaining the work and its inputs.

### Check the Mac FX estimator

The [submission ledger](phase1-r09.tsv) uses `analyze submissions` on
the exported summaries. It counts each pipeline row once. The two
three-zone off/off controls had the same staged adapter, engine DLL,
AO setting, AA off, locations and still camera. Only the timestamp
mode and output path changed. Each of the four Park visits has a
separate 24-frame burst.

| FX Park still | R09 pass mean per visit, ms | Draws per frame | Indices per frame, millions |
| --- | ---: | ---: | ---: |
| `fx-d3-aa` pass scopes | 3.49, 3.52, 3.54, 3.44 | 485–635 | 7.67–8.02 |
| `fx-d3-draw-aa` per draw | 67.05, 79.75, 64.57, 76.43 | 434–517 | 7.59–7.77 |

A clean guest without the adapter also gave 83.26 ms in Park still and
68.16 ms in orbit with per-draw timestamps. The first burst had 563
draws and 6.71 million indices per frame. The orbit burst had 456
draws and 6.72 million indices. Geometry varies between visits. Per-draw
query cost and tile execution on Venus make it unsafe to treat the
older 49.94 ms attribution as recoverable wall time. Pass scopes still
include profiling overhead. In the actual depth-copy comparison, the
two disabled Park still visits measured 3.44 and 3.36 ms with scope
timing. The two enabled visits measured 3.59 and 3.40 ms. Neither arm
changed the caster list deliberately.

Both FX controls were exploratory. One was +0.169% FPS, the other
−0.547%. Desert failed the image gate twice even when comparing two
disabled arms. Park and Flooded City were inconclusive for both controls.
That demonstrates variation without establishing that every candidate
difference is harmless. The FX profiler saw no 8× draws. FX has no NVML
gate, no NVIDIA validation result and no pipeline statistics.

## Smaller sites

* **Force fields.** `0x1cd934` is padding. The loop starts at `0x1cd940`,
  walks a list and tests the record at `0x1cd98a`. The zero-mask path
  reaches no force application. Hoisting the mask read would introduce a
  dereference on paths where no list entry was usable. The entire loop
  sampled at most about 0.21% of a CPU core in these windows. The asset
  histogram gives no live per-frame mask count. Leave it unchanged.
* **Camera.** The miss branch at `0x724e28` reaches the decrement at
  `0x724ef6` and the retry at `0x724efa`. A hit can change the next query.
  Matching explicit arguments on a miss do not establish that the scene
  or query side effects are unchanged. The scripted camera gave no
  measurable retry-loop signal. Free camera collision remains unproven.
* **Fixed strings.** `0x28ee30` forwards non-null inputs to the byte hash
  at `0x28ecc0`. Interning and lifetime management are separate. The
  final `0x76383a` call releases a temporary. In the Quality Park sample
  the two DLC ranges had zero and two hits and the playgo range had one.
  Forest had zero in all three. The larger shared intern count cannot be
  assigned to those literals. Do not keep a table entry alive across a
  reset or replace a live state query with a cached result.
* **Pacing.** The limiter has a sleep before the QPC loop at `0x24a380`.
  Uncapped NVR gave no in-loop samples. Waiting in a system call is
  outside that range. A paused or rescheduled spin could miss deadlines.
  Four ten-second stock Park and Forest windows also yielded zero
  samples in this loop. In those windows the camera loop and sphere
  wrapper were both zero, the force scan had 11–41 hits and the three
  string sites together had one hit. These are GPU-limited stock views.
  A capped, CPU-idle workload remains untested. No pacing change is enabled.

## Depth-copy ownership

In `native-ref2`, 8,678 copies produced 17,356 inferred local
acquisitions. The source and destination public counts grew from two
to 8,679 on the same objects. The profiling companion added and removed
a temporary reference to observe each count. This diagnostic triggered
the expected caller guard and cannot establish patch activation.

A separate `quality-ref3` run on the integrated reference matched the
correct 1/1/1 layout in both zones. Each role retained the same object across
13,080 observations. Both counts rose from two to 13,081, with no gaps
or inconsistent pairs. The host refused activation as expected with
`--cpu-slices`. The two acquisitions per copy are inferred from the
instructions. Both count series are directly observed.

The original `0x256250` dispatch obtains destination and source at
`0x25628b` and `0x25629d`, then borrows both for the copy at `0x2562cd`.
Neither pointer is published. Persistent resources are owned separately.
The teardown callers at `0x7687b9` and `0x7687dd` go through `0x247c20`
to `0x252190` and `0x252280`. They cannot consume one extra pair per
frame. The replacement returns one reference for each acquisition, even
if the two objects alias. The renderer test releases the two remaining
owners to zero after 150,001 successful simulated copies and partial
acquisition cases. Live observations end before process shutdown, so
the last owner releases are covered by the static trace and the test.

The first live candidate `a31800c` recorded 468 samples through copy
119,552 over 636.060 seconds in Park. The two returned counts were
one throughout with no failed copies. The three-zone Mac FX diagnostic
also returned one for each role through copy 2,816. These observations
show that the per-copy public reference trend was removed. They cannot quantify resident memory saved.

On the final `cd5108f` host, the native Park soak spanned **634.172 s**
between its first and last samples. It reached copy **118,784**. Every
one of 465 observations returned one for both resources, with no copy
failures. The final profiled burst also passed the 8/8/8 scene check.
The profiler was separate from the CPU redirects. This verifies the
per-copy ownership correction over ten minutes. It does not measure
private DXVK references or prove a VRAM decrease.

### Live comparisons for the final host

All rows here use host `cd5108f`. Each row is a separate four-session
A/B/B/A block with the **same build and options** except for the
depth flag, off in A and on in B. This isolates the incremental change
to the integrated Phase 0 renderer or to the staged stock adapter. The
reference runs against older builds are for diagnosis. One block gives
two pairs per view. This is a screen for regressions and possible gains.
It cannot establish statistical significance. P99 is the mean of the
differences in the per-view 99th percentile frame times. Lower is better.

| Renderer and cohort | Views | A FPS | B FPS | Change | Δ P99 ms | Last logged copies in B1 and B2 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Native 8× strict | 10 | 148.59 | 149.27 | +0.455% | −0.055 | 32,512 and 33,024 |
| Fast Quality strict | 10 | 215.55 | 215.78 | +0.107% | +0.033 | 51,712 and 48,128 |
| Stock strict | 10 | 28.17 | 28.18 | +0.051% | +0.080 | 8,448 and 8,448 |
| Native 8× Forest | 2 | 132.81 | 131.53 | −0.963% | +0.104 | 12,544 and 12,544 |
| Fast Quality Forest | 2 | 175.49 | 175.83 | +0.193% | +0.070 | 18,688 and 18,176 |
| Stock Forest | 2 | 29.05 | 29.03 | −0.081% | +0.019 | 3,328 and 3,328 |
| Mac FX stock | 6 | 22.17 | 22.10 | −0.294% | +0.341 | 5,120 and 5,120 |

The [per-view results](phase1-views.tsv) include both pair signs.
Native Park still fell 3.88% in aggregate with two negative pairs.
Factory gained 3.48% still and 2.67% in orbit. All three strict
aggregates are below +0.5%. There is no consistent P99 improvement.
Every enabled session verified the patch. Both resource counts stayed
at one with zero recorded failures. Each control reported inactive with no copy log.
The earlier `74faefd` Mac diagnostic gave −0.417% with −2.443 ms P99.
The latter improvement did not recur on the final host.

Every strict and Forest NVR burst also passed a separate `analyze profile`
check on its own saved frames, 48 at each layout. Native required 8/8/8
at 2560×1440 with a clean sample-shading audit. Quality required 1/1/1
at 1712×960. Stock showed 8× draws and failed the renderer's sample-shading
criterion in both arms. That criterion is distinct from Vulkan validation.
All 84 extra camera revolutions in the table passed the nine-point check.
Those observations are outside the timed windows. They test committed
poses and motion continuity. They cannot rule out a one-frame flicker.

Each still view had two independent reference captures and two candidate
captures. The [pixel checks](phase1-visual.tsv) allow two channel levels
of tolerance, 0.1% changed pixels and 20% variable baseline pixels.
All three Oasis Forest comparisons were inconclusive. Native and Quality
failed Park and Desert. Stock failed City and Desert. FX failed Park and
Desert. The remaining stills were inconclusive. A failed or inconclusive
live image is insufficient for promotion. Frame replay starts after the
producer, so a replay comparison cannot resolve this result.

As a control, `d3-native-aa` repeated the five held still views with
the flag **off on both arms**. All 20 native bursts passed the 8× check.
The control moved +2.198% overall with a −0.224 ms P99 change. Flooded
City alone moved +7.615%. Desert failed the image check. The four other
views were inconclusive. The shorter still-only block is evidence of
variability. It cannot provide a confidence interval for the longer blocks.

### Six-zone validation

Core Checks and Synchronization were active in all five final validation
sessions. Every burst passed the required NVR layout check for its mode.
Native NVR returned zero matching lines through copy 8,704 and Quality
returned zero through copy 9,216. Stock reached copy 5,632 with the patch.
Unmodified stock, stock with the inactive host and stock with the active
host each had **88 matching lines**. The first eight examples covered only part of the log.

For each session, `analyze validation` checked private, byte-identical
copies of the saved validation, game and Proton logs. Their complete
matching-line counts agree with the respective live receipts. All three
stock configurations gave the following counts. There were no
`SYNC-HAZARD` tokens or unclassified diagnostic lines. Counts include
specification references and repeated identifiers. One fault can produce multiple lines.

| Stock validation identifier | Occurrences in each configuration |
| --- | ---: |
| `VUID-vkCmdDraw-None-09600` | 20 |
| `VUID-vkCmdDrawIndexed-imageLayout-00344` | 20 |
| `VUID-vkCmdDraw-imageLayout-00344` | 20 |
| `VUID-VkGraphicsPipelineCreateInfo-Input-08733` | 8 |
| `VUID-vkCmdDrawMultiIndexedEXT-imageLayout-00344` | 20 |

The ownership change introduced no new observed identifier. Stock
still fails the zero-error requirement. A successful `vvl` invocation
only establishes that the diagnostic completed. Check the log evidence
separately.

## Evidence and limits

The [command ledger](phase1-evidence.tsv) contains 425 records. It gives
full arguments, exit
codes, evidence IDs, source revisions, result paths and each verification
command. The two verifications of a same-build A/B/B/A block are deliberate.
A row with nonzero exit is a rejection, including two negative layout
checks. The reference diagnostic `native-ref` and the initial native and
Quality Forest comparisons hit activity from another application or
compiler. Both Forest blocks were repeated from the start under fresh
names. No rejected observations enter a comparison. The first Quality
diagnostics are also excluded despite successful command exits.

* The renderer started at `50290e7fc47ab019f2c2e5793081fa9e3bbd187d`.
  The clean integrated reference `9676de7` has the same tree. The final
  candidate is `cd5108f122bca766f9f2dceb40ac65a9412a2f3f`. The candidate
  builds had no local renderer changes. The range experiment is a separate
  research build at `193214c5892d9c27d2aa097e93cd500bc8b4dba1`.
* The protected Steam 26534214 image has SHA-256
  `09854c2d45d9a72e66357e72f50cee379bb2eafe35b3d64e5e88f4eddc8613fa`.
  The final host digest is
  `c9c0837439fb6455430bfec0b64f905f728c81ee10cda01772e002844525e878`.
  All explicit stock treatments used the same adapter within each block.
  The Linux reference and bridge builds were staged under fresh names.
  GPU work used the exclusive benchmark lock. Live summaries recorded
  verified protected paths. No Steam installation or real saves changed.
* The final renderer test included the GTX 980 Ti synthetic Vulkan suite,
  required NVIDIA device, DXVK rebuild, game signatures and eight pinned
  SPIR-V captures. No game data is included here. The optional module
  replays validate shader handling only. No fixed command-stream replay
  contributed to the engine comparisons.
* Independent Gemini 4 Neon review covered the Win64 code and binaries.
  The first review led to another slot check before changing protection
  and deferred audit publication. A separate review covered the range
  experiment. The production flag remains disabled. There is no separate
  portable range, shadow, force, camera, string or limiter treatment in
  the renderer. No performance or visual result is claimed for a flag
  without an active implementation.
* DevBench started from `071e2743324d918a35fe6f85490c347505972921`.
  Private Linux archives were mounted over the canonical DevBench path
  only for the process running a command. The ledger includes the
  private mount path with the abbreviated archive commit. The final Linux timing runs used
  `fa18686` with explicit arguments on both sides. The final Mac comparisons and
  off/off controls used the same pinned host and separate private clones. Saved
  submission and validation analyses use `6571de6` and `5fed33f` or later.
  Linux summaries and logs analyzed on the Mac were copied privately and
  matched by digest. Log scans bind all three input files. Information
  from an earlier build is labeled separately.
* No independent Windows playthrough, live final-destructor instrumentation,
  free-camera collision trial, FX Vulkan validation, ten-zone expansion
  or formal multi-block performance qualification ran. No opt-in candidate
  met all promotion gates.
