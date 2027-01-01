<p align="center">
  <img src="assets/nier-devbench.png" width="160" height="160" alt="DevBench robot holding a red Supreme pipe wrench">
</p>

<h1 align="center">NieR DevBench</h1>

Persistent multi-location switching, deterministic camera & scripted motion control, zero-residual Vulkan GPU profiling, multi-zone shader-coverage discovery, locked-camera visual diffs, and isolated benchmarking workbench for **NieR:Automata** and **NieR Vulkan Renderer (NVR)**.

## Architecture

- **Blood CLI and host services** (`package.blood`, `src/*.blood`, `bin/devbench`)
  The CLI selects a Linux x86-64 NVIDIA or FX SteamOS ARM64 session layer. Both use the same camera and IPC commands, location catalog, benchmark loop, Vulkan profiler, analyzers, reports, queue and evidence store. The macOS ARM64 build also controls disposable FX guests and supports offline work and forwarded companion IPC. Blood uses the system libc directly for files, locks, timestamps and pipes. NVML, X11 and XTest are resolved on demand in `src/host_nvml.blood` and `src/host_x11.blood`. Offline commands need no GPU driver or display.
- **[Companion IPC DLL](companion/README.md)** (`companion/core/src/*.blood`)
  Blood implements the Windows loader, XInput forwarding, IPC, numeric formatting, synchronization, engine calls and camera controls.
  Dev-only MinGW-w64 x64 `xinput1_4.dll` proxy (loaded strictly inside DevBench's isolated per-run sandbox; never touches Steam's install folder or ships in NVR). Verifies 23 byte signatures in `NieRAutomata.exe` (`09854c2d45d9a72e66357e72f50cee379bb2eafe35b3d64e5e88f4eddc8613fa`), installs non-RWX near-trampoline call-site hooks at `0x75FF29` (simulation tick) and `0x743CF6` (pre-matrix camera commit), and exposes a JSON-over-newline TCP IPC server on `127.0.0.1:17920` for live phase/subphase jumps (`0x7613E0`), FastTravel (`0x358860`), player pose reset (`0x4F1720`), zero-sway camera lock, deterministic scripted motion (`still`, `orbit360`, `pan_lr`, `run_forward`), and live state/title/loading/fade introspection.
  [CPU profiling](docs/cpu-profiling.md) adds live simulation counters and per-tick recordings. Use `--cpu-slices` for Perfetto intervals, render and worker timings, native HAP statistics and a render-target allocation snapshot.
  The [engine source study](docs/nier-source-study.md) maps those intervals to the game code and compares stock GPU profiles across six Oasis zones and three FX zones.
  The [NVR v3.3 baseline](docs/phase0-baseline.md) compares the same six zones at native resolution and FSR Quality. The [live measurements](docs/phase0-live.md) include CPU timers, allocation totals and timed host comparisons. The [controlled follow-up](docs/phase0-followup.md) covers enemy behavior, Desert MSAA, reference counts, Mac AO and image comparisons. The [fixed-frame results](docs/phase0-fixed-frame.md) isolate renderer throughput and image differences for the same inputs. See [resource tracking](docs/rt-telemetry.md) and [GPU pass attribution](docs/gpu-pass-identity.md) for what the counters measure.
  On Linux, `--proton-amd-contrib` for session start or diagnostic sweeps can supply a missing optional Steam DLL in a disposable copy of stable Proton.
- **Linux NVIDIA runner** ([session layer](src/linux_nvidia.blood), [GPU guard](src/gpu_guard.blood))
  Reboot-proof state under `~/.local/state/nier-devbench/` (warm Proton 11.0 prefix, persistent DXVK/NVIDIA shader caches, disposable per-run save overlay copied read-only from real Steam saves, reflinked private launch workspace, headless Gamescope 3.17.0 + managed systemd user scopes, dedicated PipeWire null sink with strict teardown verification, automatic headless zero-GPU Steam management, state-driven title bootstrap, 1600×900 stall detection, NVML + `nvidia-smi pmon` GPU clock/throttle/competitor guard, and before/after protected-file SHA-256 integrity checks).
- **FX SteamOS ARM64 runner** ([session layer](src/fx_steamos.blood), [focus](src/fx_focus.blood), [guest guard](src/fx_guard.blood))
  The guest reuses Steam and Gamescope, launches a private game and Proton prefix in one transient user service, and verifies window ownership before sending input. All FX results are exploratory.
- **[macOS FX controller](src/macos_fx.blood)** ([host transport](tools/fx_host.py), [guest transport](tools/fx_guest.py))
  The Mac validates the guest bundle, boots a disposable APFS clone, attaches pre-run and post-run host observations and verifies the returned guest evidence. The two Linux session layers own all game operations.
- **Vulkan profiler and shader auditor** (`layers/src/*.blood`, `src/profiler.blood`, `src/discover.blood`, `src/nvr_counters.blood`)
  Blood handles Vulkan dispatch, synchronization, query pools, recording, shader identification, the sample-shading audit and chunked PPM output. The CLI converts the lossless captures to PNG.
  `VK_LAYER_LOCAL_nier_devbench` provides always-on lightweight frame/swapchain logging, unlimited repeatable per-location GPU timestamp bursts (fresh `VkQueryPool` per burst, zero residual ticks), sample-shading audits across MSAA layouts, opt-in shader capture and particle overdraw queries, and on-demand lossless 2560×1440 swapchain PNG capture. Native Blood analyzers classify all NieR passes (`R07`, `R08/DR`, `R09`, `R10`, `R11`, `X1`, `C1`, `C2`, `R12–R16`, `R17–R25`, `R26`, `R27`, `R29`, `R32_Motion`, `R32_Effects`, `R34–R49`, `R50`, `R53`, `Barriers`, `Gaps`), cross-reference observed shaders against `nier-vulkan-renderer` (`src/` & `bridge/shading/src/`), and collect per-zone NVR 3.1 activation/fallback counters.
- **Parallel Visual Diffs, Streaming HTML Reports & Unified CLI (`src/visual.blood`, `src/report.blood`, `src/ipc.blood`, `src/cli.blood`, `src/main.blood`):**
  Zero-dependency Blood RGB MAE / RMSE / PSNR / max-delta metrics, parallelized 2× nearest-neighbor side-by-side comparison crops + 8× diff heatmaps, streaming atomic self-contained HTML multi-location scorecards, and a unified CLI.

## Curated & Live-Verified Locations (`config/locations.json`)

The original runner was verified in all 10 zones on real hardware (GTX 980 Ti, 2560×1440 High, Full 8× MSAA, FSR Off) with zero camera drift (`0.000000`) and clean ground placement:
`amusement_park`, `city_ruins_center`, `resistance_camp`, `city_ruins_crater`, `desert_center`, `flooded_city`, `forest_kingdom`, `pascals_village`, `abandoned_factory`, `bunker`.

## Quick Start

All three production components pin Blood 0.0.24. If needed, run
`blood toolchain install 0.0.24` and then `blood pkg fetch` from the repository
root to populate the locked `image` package before offline builds. See the
[0.0.24 performance measurements](docs/blood-0.0.24.md) for CPU and allocation
changes in the CLI and profiler.

On Linux x86-64 the profiler
uses LLVM and Clang for the idle lookup, then links with the system C driver,
GNU ld and the GCC atomic support archive. The tested LLVM version is 23.1.5.
The [Windows cross-build](companion/README.md) uses LLVM, Clang and MinGW-w64.
Shader inspection looks for SPIRV-Tools (`spirv-val` and `spirv-dis`) in
`/usr/bin`, `/opt/homebrew/bin`, `/usr/local/bin`, then `PATH`.
Builds use `flock` or Python 3's `fcntl.flock`. Independent ABI tests use C++ clients. See the
[port and measurements](docs/blood-native.md) for the scope of the rewrite,
validation limits and performance tradeoffs.

### macOS ARM64 and the Linux ARM64 guest

Install Xcode Command Line Tools, Python 3, Blood 0.0.24 and the locked package
above. The full tests and guest build also use Homebrew Bash, LLVM and LLD 22,
MinGW-w64, SPIRV-Tools and Zig (tested with 0.17.1). Keep `blood`, `zig` and
`x86_64-w64-mingw32-gcc` on `PATH`. The scripts locate Homebrew Bash and the
LLVM and LLD tools under `/opt/homebrew` or `/usr/local`.

```bash
export BLOOD_TOOLCHAIN=0.0.24
./build.sh --cli-only
./tests/offline.sh
./companion/build.sh --check
./build.sh --target linux-arm64
```

With no arguments, `./build.sh` builds the native CLI on macOS and all three
components on Linux x86-64. The guest build leaves `bin/devbench` intact.
It stages a self-contained directory at `build/linux-arm64/` with the following
relative paths.

- `bin/devbench` is an AArch64 glibc executable. Blood emits target objects
  with Clang. [The link wrapper](tools/linux-arm64/clang) uses Zig's Linux
  startup objects and libraries for the final link.
- `layers/devbench_prof.so` and `layers/devbench_prof.json` stay together.
  The layer uses a generic ARM64 CPU target and links the atomic helpers
  statically. The only public symbol is `vkNegotiateLoaderLayerInterfaceVersion`.
- `companion/build/xinput1_4.dll` is the Windows x64 proxy.
- `config/locations.json` lets the CLI locate its project from any working directory.

For just the layer, `./layers/build.sh --target linux-arm64` writes to
`layers/build/linux-arm64/`. On Linux x86-64, `./layers/build.sh --target linux-x64`
is the default and still publishes `layers/devbench_prof.so`.
The [opt-in FX SteamOS smoke test](docs/fx-steamos-smoke.md) exercises the
guest binaries and companion on a disposable APFS clone. Use
`./tests/fx-smoke.sh --clone-only --backend` to test the managed guest CLI.
Read the [clone safety and Steam account notes](docs/fx-steamos-smoke.md#reproduce-on-the-mac) first.

State and evidence default to `$HOME/.local/state/nier-devbench`. To isolate
an offline run, set `NVR_DEVBENCH_STATE_ROOT` to an absolute, normalized
directory without symlink components. On macOS use `pwd -P` to resolve
temporary paths. Keep the same setting when calling `verify`.

### Choosing an execution backend

Put `--backend linux-nvidia` or `--backend fx-steamos` before the command.
The flag overrides `DEVBENCH_BACKEND`. Linux x86-64 defaults to
`linux-nvidia`. Linux ARM64 with the FX layer marker defaults to
`fx-steamos`. Explicit selections fail on incompatible hosts. Leave the
selector unset for offline use on macOS.

#### Run from macOS

Use a stopped, trusted launcher with Steam auto-login, the installed game and
a working slot zero. **Steam goes online and captures are private.** Read the
[FX controller prerequisites and evidence contract](docs/fx-steamos.md) before
starting. Build both targets above and install `sshpass`. This example runs
one exploratory stock control block. Choose a new output directory each time.

```bash
bin/devbench fx abba --a stock --b stock --pairs 1 --locations flooded_city \
  --motion still --seconds 3 --profile --capture-once --warmup 1 --out build/fx-aa
# Use the controller ID printed on stderr.
bin/devbench verify "$ID" --command fx --build stock
bin/devbench compare build/fx-aa/result
bin/devbench report build/fx-aa/result --out build/fx-aa/report.html
```

`fx sweep` and `fx abba` reuse the guest benchmark flags. Add `--dry-run` to
count work without booting. `--out` always selects a new **host** directory.
The host receipt has its own `macos-fx-steamos-arm64` platform. The exported
summary stays in the FX guest cohort. Both are exploratory.

#### Run inside SteamOS

Inside a disposable FX guest, copy the **whole** guest build directory to
guest storage and run from its root. A sweep manages its own session.

```bash
export DEVBENCH_BACKEND=fx-steamos DEVBENCH_IPC_PORT=17920
export NVR_DEVBENCH_STATE_ROOT="$(mktemp -d "$HOME/devbench.XXXXXXXX")"
bin/devbench session start --profile --capture
bin/devbench state
bin/devbench warp flooded_city
bin/devbench camera lock
bin/devbench camera motion still
bin/devbench session stop
bin/devbench sweep --build stock --locations flooded_city --seconds 3 --profile-draws --capture --warmup 1
# Use the ID printed by the sweep, in this same guest and state directory.
bin/devbench verify "$ID" --command sweep --build stock
```

FX uses `stock` by default for `session start`. Its optional `fx-msaa`
selection stages the installed ARM64 Vulkan layer from
`$HOME/NVR/arm64/build`. Linux x86-64 keeps its existing `live-v31` default
and staged `build-nvr` workflow. Renderer builds, renderer tests and VVL
are unavailable through the FX backend.

Receipts and summaries include the backend, platform and qualification tier.
Untagged historical files belong to `linux-nvidia`. Verify and query history
in the originating backend. Cross-platform timing comparisons and queue
resumes fail. Within FX, comparisons stay exploratory, strict comparison
fails, and `analyze qualify` cannot grant release eligibility. See
[guest checks and limitations](docs/fx-steamos-smoke.md#guest-checks-and-evidence).

### Build cache and Linux runner

Unchanged builds verify the saved compiler outputs before reusing them.
Keep [the shared build helper](tools/build-cache.sh) with the component
directories. Run `DEVBENCH_FORCE_REBUILD=1 ./build.sh` to bypass DevBench's
reuse checks for all three products. Blood's own compiler cache stays enabled.
For CLI changes, `./build.sh --cli-only` leaves the companion and profiler
untouched. Each build entry point takes the shared benchmark lock before
compilation and exits if a timed session holds it. Replacing a changed CLI
also requires exclusive access so existing renderer jobs keep their executable.

```bash
# Set this to the actual renderer worktree containing your edits.
SRC="$HOME/Projects/nier-vulkan-renderer"

# Build native companion DLL + Vulkan profiler layer + Blood CLI binary (bin/devbench)
./build.sh

# Test all three packages. Root tests alone do not include the two nested suites.
export BLOOD_TOOLCHAIN=0.0.24
blood check
blood lint
BLOOD_NO_VERDICT_CACHE=1 blood test --release
(cd layers && blood check && blood lint && BLOOD_NO_VERDICT_CACHE=1 blood test --release)
(cd companion/core && blood check && blood lint && BLOOD_NO_VERDICT_CACHE=1 blood test --release)
./tests/build.sh
./tests/build-workflow.sh
./tests/windows-build.sh
./tests/idle.sh  # C++20 client, concurrent counters and layer build checks

# Opt-in hardware Vulkan + Khronos Validation / SyncVal 21-burst stress test
# Requires Vulkan and X11 development headers, G++, glslangValidator,
# the validation layer, bwrap, Xvfb and xrandr. Uses a private display.
./tests/vulkan.sh

# Exercise shader selection and overdraw on the synthetic workload.
# Requires host query reset, pipeline statistics and precise occlusion.
DEVBENCH_TEST_OVERDRAW=1 ./tests/vulkan.sh

# Interactive single-session control
./bin/devbench session start --build live-v31 --profile --capture
./bin/devbench state
./bin/devbench warp flooded_city
./bin/devbench camera lock
./bin/devbench camera motion orbit360 --duration 8 --radius 4
./bin/devbench session stop

# Multi-location sweep (still + scripted motion + GPU pass profile + lossless capture)
./bin/devbench sweep --build live-v31 --locations all --motion still,orbit360 --seconds 6 --profile --capture

# Interleaved multi-location A/B/B/A comparison
./bin/devbench abba --a stock --b live-v31 --locations amusement_park,flooded_city,forest_kingdom,abandoned_factory --pairs 1

# Preview one balanced block with at most four sessions and one still per visit
./bin/devbench abba --a stock --b live-v31 --blocks 1 --max-sessions 4 \
  --locations abandoned_factory,flooded_city --motion still,orbit360 --profile --capture-once --dry-run

# Multi-zone shader coverage discovery & Khronos VVL + SyncVal
./bin/devbench discover --src "$SRC" --build live-v31 --locations all
./bin/devbench vvl --build live-v31 --locations amusement_park,flooded_city,forest_kingdom,abandoned_factory

# Offline analysis of saved profiler bursts, shader coverage, counter logs, and frame logs
./bin/devbench analyze profile <path/to/burst.done>
./bin/devbench analyze cpu <path/to/cpu.csv> --budget-ms 8.333 --trace cpu.trace.json
./bin/devbench analyze cpu <path/to/cpu.csv> --segments 4 --trace session.trace.json
./bin/devbench analyze capture frame.ppm --out frame.png
./bin/devbench analyze discover --src "$SRC" --prof-dir <prof_dir>
./bin/devbench analyze counters --dxvk <d3d11.log> --stderr <steam-524220.log>

# Compare all RGB pixels without rendering a heatmap, strip or crops
./bin/devbench diff before.png after.png --out runs/metrics --metrics-only

# Historical renderer datasets, using readers from the selected revision
./bin/devbench analyze paired --src "$SRC" <trial-directory>
./bin/devbench analyze verify-results --src "$SRC" <release-results>
./bin/devbench analyze windows --src "$SRC" <saved-window-directory>

# Build / test NVR & generate self-contained HTML scorecard
./bin/devbench test-nvr --src "$SRC"
TAG="candidate-$(date -u +%Y%m%d-%H%M%S)"
./bin/devbench build-nvr --src "$SRC" --name "$TAG"
./bin/devbench report ~/.local/state/nier-devbench/runs/<run-dir>
```

The historical readers use the selected renderer's Python scripts. The paired
reader supports `--before`, `--after`, `--start` and `--stop`. The release checker
accepts `--partial` for incomplete grids and checks the existing summary. The
window reader summarizes a private copy and discards generated CSVs.

Saved profiles use the burst's first frame and frame count to seek into
ordered native layer logs. Other CSV layouts use the sequential reader.
An unfinished final frame is ignored. The event and shader readers reuse
field storage across rows.

## Shader diagnostics

`analyze profile` reports the pipeline's `raster_samples` separately from
the bound first color view's `color_samples` and depth view's `depth_samples`
on each `shaders[]` row. Use `pass_tag` to find the pass. For example, an
8× rasterizer with `color_samples=1` and `depth_samples=8` shows mixed
attachments. Distinct combinations stay separate even for a reused pipeline.
The analyzer joins existing render events offline, including for previously
recorded bursts. Missing attachment counts remain unknown and are omitted.
Use [sample coverage](docs/sample-coverage.md) to require a specific
layout, shader and image size on the same draw.

### Measure particle overdraw

First use an ordinary draw profile to find the full lowercase SHA-256
fingerprints of the fragment shaders in the current build. Supply one to
eight of them in a separate diagnostic run. A shader rewrite changes its
fingerprint. Use `--profile-only` to keep these probes out of FPS comparisons.

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
"$DB" sweep --build "$TAG" --locations flooded_city --motion still \
  --profile-only --warmup 10 --profile-draws --opt NIER_DEVBENCH_OVERDRAW="$SHA1,$SHA2"
"$DB" verify "$ID" --command sweep --src "$SRC" --build "$TAG"
"$DB" analyze profile "$HOME/.local/state/nier-devbench/runs/$SESSION/prof/$BURST.done"
"$DB" verify "$ANALYSIS_ID" --command analyze
```

In `particle_coverage[]`, check the shader, render extent and raster sample
count. Require a valid profile, complete coverage and a matching total of
draws in `shaders[]`. An absent shader has no row. A zero is meaningful
only when both queries were available. Missing pairs increment `draws_missing`.
Check each expected shader separately, especially when comparing builds.

* `invocations_per_screen` divides fragment invocations by render pixels
  and burst frames. It includes repeated work and may include helpers.
* `passing_screen_equivalents` divides precise occlusion samples by pixels,
  raster samples and frames. It includes repeated and partial coverage.
  The difference from the invocation count cannot establish a discard rate.
* `excess_passing_layers_per_frame` sums samples beyond one full layer
  separately for each rendering scope and shader, then normalizes to
  screen equivalents per frame. On a single-layer target covering that
  extent this is a lower bound on repeated passing samples. It cannot
  identify unique pixels, visible opacity or removable work.
* `zero_passed_invocation_fraction` measures how much shading came from
  draws with no passing samples. `quarter_screen_invocation_fraction`
  measures the share from draws invoking the shader at least once per
  four render pixels in aggregate, regardless of spatial distribution.
* `draw_sequences` and `longest_draw_sequence` describe consecutive draws
  for the same shader, extent and raster count in each rendering scope.
  Check `incomplete_draw_scopes` and `scopes_with_clears` before using them.
  `busiest_sequence_fraction` is the share of all invocations in the
  heaviest consecutive sequence of each scope, summed across scopes.
  It is omitted for incomplete groups, missing draws and in-scope clears.
  Adjacent draws can still use different resources and blend states.
  `by_sequence` groups them by one-based position for that shader in each
  rendering scope. Compare measured and targeted counts. An ordinal can
  correspond to different geometry as the camera moves.

For a separate validation run, use `vvl --profile-draws` with the same
build, locations and `--opt` selection. Check the [validation log status](docs/sample-coverage.md#validation-logs)
and `vvl_examples` in the summary.

This opt-in burst brackets eligible one-shot primary draws with fragment
statistics and precise occlusion queries. It requires enabled pipeline
statistics, precise occlusion and host query reset. It leaves device
features unchanged, skips nested application queries and has space for
32,768 measured draws per burst. Leave `NIER_DEVBENCH_OVERDRAW` unset for
timing comparisons. Per-draw queries perturb execution. Each sweep burst
starts at a fresh camera pose and records 24 frames.

### Inspect a selected shader

Use the full lowercase SHA-256 from the profiler's shader list. A profiled sweep
accepts up to eight comma-separated fingerprints with
`--opt NIER_DEVBENCH_SPIRV=<SHA-256>[,...]`. Only matching modules created
during that session are saved. Keep the captures private.

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
"$DB" sweep --build "$TAG" --locations flooded_city --motion still --profile-only \
  --opt "NIER_DEVBENCH_SPIRV=$SHA"
"$DB" verify "$SWEEP_ID" --command sweep --src "$SRC" --build "$TAG"
FILE="$HOME/.local/state/nier-devbench/runs/$SESSION/prof/$SHA.spv"
"$DB" analyze spirv "$FILE" --sha256 "$SHA"
"$DB" verify "$ID" --command analyze
```

Set `SESSION` to the sweep's session ID and `ID` to the evidence ID printed
by the analysis. The analyzer accepts regular, non-symlinked `.spv` files
directly under a session's `prof` directory, up to 16 MiB. It checks the
digest and validates a private snapshot with SPIRV-Tools for Vulkan 1.3
with scalar block layout enabled. The disassembly uses numeric IDs and no
color. Install `spirv-val` and `spirv-dis` under `/usr/bin` for this command
and its synthetic Blood tests. Verification rechecks the input module and
disassembly. Verify the sweep separately for the build and run details.

### Replay captured shaders in renderer tests

For renderer revisions that support replay, select one to eight distinct
lowercase SHA-256 digests from the same private session. Use the 32-character
lowercase hexadecimal session ID. Keep the original files in place so the
receipt stays verifiable.

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
"$DB" test-nvr --src "$SRC" --spirv-replay "$SESSION/$SHA1,$SHA2"
"$DB" verify "$ID" --command test-nvr --src "$SRC"
```

DevBench checks each `runs/$SESSION/prof/<sha256>.spv` with the same path,
size, digest and Vulkan validation as `analyze spirv`. After clearing inherited
`NVR_TEST_*` settings, it passes the private profile directory as
`NVR_TEST_SPIRV_REPLAY` and the selected comma-separated digests as
`NVR_TEST_SPIRV_REPLAY_SHA256` to the tests. The suite must print a separate
`PASS SPIR-V replay <sha256>` line for each selected module. DevBench rechecks
each file before reporting success. Verification checks the same exact
lines and requires the receipt to bind all selected paths and digests. Replay is
independent of `--gpu` and `--dxvk`.

## Live engine checks

The [Phase 1 results](docs/phase1-engine.md) cover the ten-minute COM
ownership test, the live comparisons and the decision to keep defaults off.

The [engine trial guide](docs/engine-trials.md) covers the optional
stock adapter, proof of depth-copy execution, CPU sampling and orbit
checks. Validate the actual input layout on every Quality trial. Keep
the host, companion timing redirects and renderer-only replay separate.

## Compare captures

For runs where the game moves between visits, use the optional
[fixed-frame diagnostic](docs/frame-replay.md) to check one recorded
D3D11 frame per view on both builds. It measures renderer throughput
and checks the result against the game’s original back buffer. The
[Phase 0 comparison](docs/phase0-fixed-frame.md) gives all 12 view
deltas, the Desert shader controls and the verified command ledger.

`diff --metrics-only` writes just `comparison.json` and records that file
in evidence. Existing images in the output directory stay untouched. Use a
fresh directory for a full `diff` when you need the strip and crops for review.

Use [`visual-regression`](docs/visual-regression.md) to compare saved PNGs
against repeated historical captures, check named regions and flag flicker
in phase-matched sequences.

## Budget a benchmark

`sweep`, `abba`, `discover` and `vvl` accept `--dry-run` to preview work
without Steam, output directories or command evidence. A preview validates
the requested locations but skips candidate and source verification. Its
durations exclude startup, travel, readbacks and retries.

Use `sweep --profile-only` for guarded GPU diagnostics without FPS windows.
When the selected DXVK bridge includes `nier_engine_opt.dll`, DevBench
stages it alongside DXGI. Use `build-nvr --dxvk` for changes to that bridge.
The host stays separate from the development XInput companion. An explicit
`--opt NVR_OPT_STATE_FLUSH=0` or `=1` reaches the host for diagnostics.
Inherited settings are cleared, and the Phase 0 host installs no patches.
Check the per-session `engine_host` entries in `summary.json` for the
bridge's initialization status, executable digest, site checks and active
patch count. A missing entry provides no evidence that the DLL loaded.

Read the [phase timing guide](docs/phase-timing.md) to compare planned work
with elapsed time, interpret retries and inspect interrupted runs.

`abba` defaults to two A/B/B/A blocks. `--blocks` and `--pairs` are aliases.
`--max-sessions` rejects oversized plans before hashing staged builds.
`sweep` and `abba` support `--capture-once` for one still after the first
motion of each visit. All requested timings and profiles are preserved.

Timed commands take the exclusive benchmark lock before checking compilers
and persistent GPU activity. They hold it through Steam and game startup,
warps, warm-up, sampling, captures and teardown across all sessions and
repeats. Completion or failure releases the lock. VVL skips the lock and
timing checks. The [retry guide](docs/benchmark-retries.md)
explains how to interpret a rejected window and find its full history.

After a warp, DevBench retries a player pin only when the companion explicitly
reports `arrival pending`. Up to four pauses of 125, 250, 500 and 1,000 ms
share the original IPC deadline. Disconnects and timeouts are never replayed.

For an [enemy-stop observation](docs/cpu-profiling.md#observe-the-tower-encounter),
`warp tower_9s` loads a combat encounter at its native spawn. This diagnostic
has no benchmark pose and is excluded from `--locations all`.

Each timing row records [scene quality](docs/scene-quality.md), including
observed player pinning, enemy AI state and camera drift. Keep Forest Kingdom
as a separate stress run. For controlled comparisons on Linux NVIDIA use
`--hold-enemies --strict-scene` on `sweep` or `abba`. This requires observed
enemy stops throughout the timed interval. The catalog has no scenes
certified to be combat-free without controls.

## Agent workflow and evidence

Use the [local agent policy](agents/policy.md) and [installation instructions](agents/README.md).
Builds, tests and shader discovery require an explicit renderer source directory.
For a nested checkout use the renderer directory itself, such as `$PWD/nvr23`.
DevBench records the Git revision, local changes and a digest of the actual source
files. Builds and tests compare the isolated copy against that digest.

- `test-nvr` runs the standard renderer suite. Add `--gpu` for the synthetic GPU tests or
  `--dxvk` to rebuild the patched DXVK source tree and run its optional checks. Both can be combined.
  For hardware coverage, use `--gpu --require-nvidia` on Linux. DevBench
  samples GPU 0 through NVML and checks the PCI vendor and model from
  `nvidia-smi` against the particle, sprite and six resolution tests. With
  NVIDIA PCI vendor `10de`, the model names may differ by a leading
  `NVIDIA `. Older receipts retain exact matching. A software device, mixed
  models, skips or missing test results fail the command. Verification
  repeats the output checks from the receipt without using a GPU.
  DevBench includes [two recorded routes](tests/fixtures/routes) for the renderer's
  camera tests. Each contains the original summary, camera and frame data.
  For each route, a recording alongside the renderer checkout takes precedence
  over the bundled copy. Standalone checkouts need no external recordings.
  Inherited `NVR_TEST_*` environment settings are cleared, including private replay paths.
- `build-nvr` uses the installed baseline DLLs by default. Use `--dxvk` for bridge changes.
  DLLs left in the source checkout are ignored.
- Linux NVIDIA sessions and benchmarks accept `stock`, `live-v31` and intact candidates from
  `build-nvr`. Use a fresh name to rebuild a historical candidate without evidence.
  DevBench checks both ABBA arms before starting the game.

### Compiler cache

`test-nvr` and `build-nvr` look for `ccache` on the build PATH. Each
toolchain uses its renderer hook when available. Older checkouts can use
[private compiler launchers](docs/legacy-cache.md) for compile-only commands.
Preflight on stderr shows the native and DXVK modes, reasons and Ninja workspace.
DevBench gives each run its own configuration and statistics log. The
shared local store is `~/.local/state/nier-devbench/cache/ccache` with
a 2 GB target size. Inherited remote storage and relaxed hash checks are
cleared. Shader generation, generated-file comparisons and tests still run.

Use `--no-ccache` for a compiler-cache bypass. To disable one toolchain,
set `NVR_CCACHE=0` or `NVR_BRIDGE_CCACHE=0`. The `cache` object in verified
build and test evidence reports the selected modes, compiler identities,
cache paths and per-command hits and misses when available. Counts are
unknown without a recorded hit or miss. Older receipts remain verifiable.

### Reuse a DXVK workspace

With `--dxvk`, add `--dxvk-cache NAME` to keep a development Ninja tree.
Use a stable cache name and a fresh candidate name. For example, after
setting `SRC` to the intended checkout, run the following commands.

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
"$DB" test-nvr --src "$SRC" --dxvk --dxvk-cache iteration
TAG="candidate-$(date -u +%Y%m%d-%H%M%S)"
"$DB" build-nvr --src "$SRC" --name "$TAG" --dxvk --dxvk-cache iteration
```

DevBench separates trees by checkout, bridge recipe, cross compilers and
build settings under `~/.local/state/nier-devbench/cache/dxvk-objects`.
The DXVK link uses `SOURCE_DATE_EPOCH=0` by default for reproducible DLLs.
An explicit epoch is honored and selects a separate tree.
A lock protects each tree through source tests. The renderer rechecks
archives, applies patches and synchronizes sources. Candidates still use
separate stages. Named trees have no automatic size limit. Retire unused
trees when idle. For a fresh bridge build, omit `--dxvk-cache` and add
`--no-ccache`. Using both flags together permits Ninja to reuse existing objects.

### Verify an invocation

DevBench prints an evidence ID on stderr and keeps normal stdout available for scripts.
For example, set `ID` to the ID from the relevant command and check the claim.

```bash
./bin/devbench verify "$ID" --command test-nvr --src "$SRC"
./bin/devbench verify "$ID" --command build-nvr --src "$SRC" --build "$TAG"
./bin/devbench verify "$ID" --command abba --src "$SRC" --build "$TAG"
```

Each example expects its own ID. Verification checks the expected command, successful
exit, stored output and any recorded artifacts or staged builds. With `--src` it
also compares the checkout path, revision, status and source contents. Check the
returned arguments for flags, locations and coverage before making a claim.
The evidence directory under `~/.local/state/nier-devbench/` holds `<ID>.json`
and `<ID>.out`. A failed run cannot verify as successful. Help, argument errors
and rejected preflight checks do not produce success records. Offline analysis
proves which command ran and what it returned. Verify the original run ID separately
to establish the provenance of its inputs.

## Guardrails

- Builds and benchmark sessions leave `$HOME/.local/share/Steam/steamapps/common/NieRAutomata/`, real Steam saves, `$HOME/.local/share/nier-vulkan-2.1`, and `$HOME/Projects/nier-vulkan-renderer` unchanged.
- By default, persistent caches, warm prefixes, staged builds, and run outputs live under `$HOME/.local/state/nier-devbench/`.
