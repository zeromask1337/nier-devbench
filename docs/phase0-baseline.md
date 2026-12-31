# NVR v3.3 residual bottlenecks on Oasis

The largest remaining native GPU costs are Factory geometry and lighting
(R26) and the Flooded City and Forest effects passes. C2 fell from
4.47–8.45 ms in the [stock study](nier-source-study.md) to 0.09–0.12 ms
at native resolution. Revisit C2 only if a new capture shows a regression.

## What changed

Means are in milliseconds per instrumented frame. The delta compares native
NVR with stock before rounding. CPU columns show the scene tick's share
of elapsed present time for native and Quality. VRAM is the highest total
device occupancy observed by the NVML guard, in MiB, for stock, native and
Quality respectively.

| Zone | Stock GPU | Native GPU | Delta | Quality GPU | Scene share (%) | VRAM (MiB) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Amusement Park | 33.94 | 6.90 | -27.04 | 7.04 | 47.1 / 37.2 | 6041 / 4857 / 3623 |
| City Ruins Center | 37.36 | 7.72 | -29.64 | 7.55 | 35.4 / 33.3 | 6041 / 4883 / 3879 |
| Flooded City | 38.79 | 9.76 | -29.03 | 8.98 | 24.5 / 27.1 | 6041 / 4883 / 3879 |
| Forest Kingdom | 37.75 | 10.28 | -27.47 | 9.48 | 30.4 / 32.3 | 6025 / 5132 / 3872 |
| Desert Center | 38.33 | 8.41 | -29.92 | 8.25 | 23.2 / 23.3 | 5993 / 5116 / 3872 |
| Abandoned Factory | 46.80 | 9.88 | -36.92 | 8.04 | 24.6 / 29.5 | 5993 / 5116 / 3856 |

| Zone | R26 stock → native | Native effects | Largest native fragment shader by attributed draw time | Native / Quality scene tick |
| --- | ---: | ---: | --- | ---: |
| Amusement Park | 14.25 → 2.00 | 0.54 | R26 `0123442efe2e` 0.342 | 3.52 / 2.51 |
| City Ruins Center | 12.19 → 2.10 | 1.05 | R09 `e0d27fbfbe25` 0.403 | 2.51 / 2.48 |
| Flooded City | 14.56 → 2.37 | 2.80 | R32_Effects `f45ef52a6e69` 0.964 | 2.36 / 2.39 |
| Forest Kingdom | 14.76 → 2.84 | 2.77 | R32_Effects `d23ca03f9f91` 0.927 | 3.07 / 3.00 |
| Desert Center | 16.76 → 2.23 | 1.30 | R26 `8ec2d1d045bd` 0.553 | 1.96 / 1.95 |
| Abandoned Factory | 28.52 → 4.22 | 1.21 | R26 `d47fcbc07bf9` 1.617 | 2.25 / 2.26 |

Quality's largest shader attribution was compute scope `1a5572abf1c9`
in Other at 1.368–1.375 ms in every zone. Its precise function is unresolved.
Scope time can include other work. The native repeat kept Factory R26 at
4.23 ms and Forest effects at 2.62 ms. Park's scene tick dropped to 2.48 ms
on the repeat, so prioritize measuring its variance before optimizing it.

- **Phase 1** — Use the draw, replay and lane timers to separate submission
  cost from game work and synchronization. Scene share alone cannot
  establish a CPU bottleneck.
- **Phase 2** — Native occupancy peaked at 5,132 of 6,144 MiB. Check the
  actual render-target descriptors and lifetimes before reducing buffers.
  Cumulative resource creation and concurrent device occupancy differ.
- **Phase 3** — Target R26 in Factory and effects in Flooded City and
  Forest. Keep the Quality compute scope separate until attributed.

## Sampling and limits

The GTX 980 Ti ran driver 580.196.11 at 1455 MHz on an i5-11400F. Each
sweep recorded six 24-frame still bursts at 2560×1440 output. Native
used 8× MSAA. The FSR 3.1.4 log confirmed single-sample 1712×960 input
for Quality. Stock retained the game cap and NVR used HighFPS. Present
rates across the first native and Quality bursts were 98.8–141.1 and
107.7–148.4 FPS. These diagnostic windows include profiling cost and
cannot establish sustained performance at 140–200+ FPS or an FPS gain.

For each zone, DevBench analyzed 24 consecutive present intervals and the
24 scene starts inside them. QPC alignment interpolates measured offsets
between raw and monotonic clocks, so boundaries are approximate. Share is
the sum of scene durations divided by present duration. It includes waits,
overlaps GPU work and excludes CPU work outside the scene. The guard can
poll before or after a burst and includes other desktop use. Individual
pass and shader times overlap. Avoid adding them.

**Desert Center failed the additional strict MSAA audit twice.** At full
resolution the two visits had 4,276 and 4,207 matching 8× draws. Both had
24 R32_Effects draws using sample shading with fragment module
`c43c65f91c94` and two R26 draws with unknown raster sample count.
Both strict commands and their verifications exited 1. The table uses
the separately verified timing-only analyses for this zone. The other
five native zones passed both visits. All six Quality activation checks
passed. Desert had two unknown raster counts there too. Single-sample
activation does not test 8× coverage. See [coverage rules](sample-coverage.md).

## Reproduction and evidence

[Per-zone results](phase0-profiles.tsv) include the repeat, all reported
passes, top three shader attributions with full hashes and a receipt label
for each CPU, profile and timeline analysis. [Receipt ledger](phase0-evidence.tsv)
lists exact command arguments, verification arguments, exits and full
DevBench evidence IDs. It includes the two failed checks. All 88 other
entries exited 0 and verified 0. Oasis keeps the receipts in
`$HOME/.local/state/nier-devbench/evidence/<ID>.json` and sweep summaries in
`$HOME/.local/state/nier-devbench/runs/<output-name>/summary.json`.
DevBench verified protected paths in all four sweeps.

Used a clean, private DevBench PR #14 checkout at
`cdd35faef5eab34d0b9363311d551bd5659a8cf9` mounted at the canonical path.
NVR was clean at `33d487a1ff802cc3817ca42c07b11e7b59956ed7`. The stage
is `$HOME/.local/state/nier-devbench/builds/p0-33d487a-20261231-142007`.
The original test used `--gpu --require-nvidia --dxvk`. Private SPIR-V
replay, validation layers, visual regression and ABBA are outside this
diagnostic series. Use fresh output names to rerun.

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
SRC="$HOME/Projects/nier-vulkan-renderer"
TAG="p0-33d487a-$(date -u +%Y%m%d-%H%M%S)"
zones=amusement_park,city_ruins_center,flooded_city,forest_kingdom,desert_center,abandoned_factory
"$DB" test-nvr --src "$SRC" --gpu --require-nvidia --dxvk --dxvk-cache blood-workflows
"$DB" build-nvr --src "$SRC" --name "$TAG" --dxvk --dxvk-cache blood-workflows
common=(--build "$TAG" --locations "$zones" --profile-only --profile-draws --cpu-slices --proton-amd-contrib --warmup 1)
runs="$HOME/.local/state/nier-devbench/runs"
"$DB" sweep "${common[@]}" --opt NIER_FSR=off --out "$runs/$TAG-native"
"$DB" sweep "${common[@]}" --opt NIER_FSR=quality --opt NIER_TEMPORAL=fsr3 --out "$runs/$TAG-quality"
```

For each command use its newly printed evidence ID and the corresponding
`verify` arguments from the ledger. Substitute the current source path and
build name. Keep the complete sweep and raw profile files with the clock
readings when reproducing per-zone CPU windows.

## Phase 1 instruction map

These RVAs are instruction boundaries checked against Steam build
`26534214`, image base `0x140000000`, SHA-256
`09854c2d45d9a72e66357e72f50cee379bb2eafe35b3d64e5e88f4eddc8613fa`.
The checks establish locations only. Phase 0 enables no production patch.

| Candidate | Verified RVAs and instructions | What still needs proof |
| --- | --- | --- |
| State flush | Entry `0x2554F0`. Direct callers `0x255F4D`, `0x256D0B`, `0x256DEB`, `0x256EE3`, `0x256FE3`, `0x257102`, `0x2571B2`. Both `0x256451` and `0x256491` store 1 to `[rcx+0xB0]`. | Preserve null unbinds, stage isolation and reset behavior. |
| Topology | Calls via `[rax+0xC0]` at `0x256D84`, `0x256E72`, `0x256F61`, `0x25706F`, `0x25713F`, `0x2571EF`. | Invalidate cached topology on external changes. |
| Shadow submission | Guard `0x848890`, mask `0x8488C8`, loop `0x78F6E0`, call `0x77E1EB` → `0x243650`. | Coordinate with NVR cascade cadence and test orbit continuity. |
| VFX | `0x1CD934` is padding. Loop `0x1CD940`, mask test `0x1CD98A`, backedge `0x1CD9D4`. | Check side effects in the zero-mask path. |
| Camera | `0x724E21` → `0x7C2DB0`, miss branch `0x724E28` → `0x724EF6`, retry `0x724EFA` → `0x724E10`. | Confirm retry inputs and state are identical. |
| String lookup | `0x76348D` for `DLC_installed`, `0x7637C0` and `0x763801` for `playgo_done` call `0x28EE30`. The call at `0x76383A` targets `0x150C60`. | Establish ownership and reset lifetime. |
| Depth copy | Entry `0x256250`, GetResource calls `0x25628B` and `0x25629D`, copy `0x2562CD`. | Trace ownership and releases before asserting a leak. |
| Limiter | Loop `0x24A380`, QPC call `0x24A388`, branch back at `0x24A3C4`. | Check deadline accuracy, pacing and HighFPS interaction. |
