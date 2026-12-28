<p align="center">
  <img src="assets/nier-devbench.png" width="160" height="160" alt="DevBench robot holding a red Supreme pipe wrench">
</p>

<h1 align="center">NieR DevBench</h1>

Persistent multi-location switching, deterministic camera & scripted motion control, zero-residual Vulkan GPU profiling, multi-zone shader-coverage discovery, locked-camera visual diffs, and isolated benchmarking workbench for **NieR:Automata** and **NieR Vulkan Renderer (NVR)**.

## Architecture

- **Blood CLI and host services** (`package.blood`, `src/*.blood`, `bin/devbench`)
  The CLI, isolated runner, GPU guard, renderer operations and analyzers build into a single Linux x86-64 executable. Blood uses the system libc directly for files, locks, timestamps and pipes. NVML, X11 and XTest are resolved on demand in `src/host_nvml.blood` and `src/host_x11.blood`. Offline commands need no GPU driver or display.
- **[Companion IPC DLL](companion/README.md)** (`companion/core/src/*.blood`)
  Blood implements the Windows loader, XInput forwarding, IPC, numeric formatting, synchronization, engine calls and camera controls.
  Dev-only MinGW-w64 x64 `xinput1_4.dll` proxy (loaded strictly inside DevBench's isolated per-run sandbox; never touches Steam's install folder or ships in NVR). Verifies 23 byte signatures in `NieRAutomata.exe` (`09854c2d45d9a72e66357e72f50cee379bb2eafe35b3d64e5e88f4eddc8613fa`), installs non-RWX near-trampoline call-site hooks at `0x75FF29` (simulation tick) and `0x743CF6` (pre-matrix camera commit), and exposes a JSON-over-newline TCP IPC server on `127.0.0.1:17920` for live phase/subphase jumps (`0x7613E0`), FastTravel (`0x358860`), player pose reset (`0x4F1720`), zero-sway camera lock, deterministic scripted motion (`still`, `orbit360`, `pan_lr`, `run_forward`), and live state/title/loading/fade introspection.
- **Persistent Isolated Runner & GPU Guard (`src/runner.blood`, `src/gpu_guard.blood`, `src/locations.blood`, `src/nvr_ops.blood`):**
  Reboot-proof state under `~/.local/state/nier-devbench/` (warm Proton 11.0 prefix, persistent DXVK/NVIDIA shader caches, disposable per-run save overlay copied read-only from real Steam saves, reflinked private launch workspace, headless Gamescope 3.17.0 + managed systemd user scopes, dedicated PipeWire null sink with strict teardown verification, automatic headless zero-GPU Steam management, state-driven title bootstrap, 1600×900 stall detection, NVML + `nvidia-smi pmon` GPU clock/throttle/competitor guard, and before/after protected-file SHA-256 integrity checks).
- **Vulkan profiler and shader auditor** (`layers/src/*.blood`, `src/profiler.blood`, `src/discover.blood`, `src/nvr_counters.blood`)
  Blood handles Vulkan dispatch, synchronization, query pools, recording, shader identification, the sample-shading audit and chunked PPM output. The CLI converts the lossless captures to PNG.
  `VK_LAYER_LOCAL_nier_devbench` provides always-on lightweight frame/swapchain logging, unlimited repeatable per-location GPU timestamp bursts (fresh `VkQueryPool` per burst, zero residual ticks), Vulkan-spec 8× sample-shading audit, and on-demand lossless 2560×1440 swapchain PNG capture. Native Blood analyzers classify all NieR passes (`R07`, `R08/DR`, `R09`, `R10`, `R11`, `X1`, `C1`, `C2`, `R12–R16`, `R17–R25`, `R26`, `R27`, `R29`, `R32_Motion`, `R32_Effects`, `R34–R49`, `R50`, `R53`, `Barriers`, `Gaps`), cross-reference observed shaders against `nier-vulkan-renderer` (`src/` & `bridge/shading/src/`), and collect per-zone NVR 3.1 activation/fallback counters.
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
Builds use `flock`. Independent ABI tests use C++ clients. See the
[port and measurements](docs/blood-native.md) for the scope of the rewrite,
validation limits and performance tradeoffs.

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

Each timing row records [scene quality](docs/scene-quality.md), including
observed player pinning, enemy AI state and camera drift. Keep Forest Kingdom
as a separate stress run. Use `--strict-scene` on `sweep` or `abba` to reject
unverified scenes. The shipped catalog has no confirmed quiet locations yet.

## Agent workflow and evidence

Use the [local agent policy](agents/policy.md) and [installation instructions](agents/README.md).
Builds, tests and shader discovery require an explicit renderer source directory.
For a nested checkout use the renderer directory itself, such as `$PWD/nvr23`.
DevBench records the Git revision, local changes and a digest of the actual source
files. Builds and tests compare the isolated copy against that digest.

- `test-nvr` runs the standard renderer suite. Add `--gpu` for the synthetic GPU tests or
  `--dxvk` to rebuild the patched DXVK source tree and run its optional checks. Both can be combined.
  Inherited `NVR_TEST_*` environment settings are cleared, including private replay paths.
- `build-nvr` uses the installed baseline DLLs by default. Use `--dxvk` for bridge changes.
  DLLs left in the source checkout are ignored.
- Sessions and benchmarks accept `stock`, `live-v31` and intact candidates from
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

- Builds and benchmark sessions leave `/home/flippy/.local/share/Steam/steamapps/common/NieRAutomata/`, real Steam saves, `/home/flippy/.local/share/nier-vulkan-2.1`, and `/home/flippy/Projects/nier-vulkan-renderer` unchanged.
- All persistent caches, warm prefixes, staged builds, and run outputs live under `/home/flippy/.local/state/nier-devbench/`.
