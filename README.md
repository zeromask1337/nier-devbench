# NieR DevBench

Persistent multi-location switching, deterministic camera & scripted motion control, zero-residual Vulkan GPU profiling, multi-zone shader-coverage discovery, locked-camera visual diffs, and isolated benchmarking workbench for **NieR:Automata** and **NieR Vulkan Renderer (NVR)**.

## Architecture

- **Native Blood CLI & Core Engine (`package.blood`, `src/*.blood`, `c/host_bridge.c`, `bin/devbench`):**
  The entire DevBench CLI, IPC client, location registry, GPU guard, isolated session runner, NVR build/test ops, GPU burst analyzer, shader coverage auditor, NVR counter parser, 2560×1440 visual diff/heatmap renderer, and self-contained HTML scorecard generator are implemented in **Blood** (`blood 0.0.23`), compiling to a single 3.8 MiB native binary (`bin/devbench`) linking only `libc.so.6` (with dynamic `dlopen` bridges for `libnvidia-ml.so.1`, `libX11.so.6`, and `libXtst.so.6`). The original Python implementation (`devbench/`) is preserved for side-by-side parity testing and reproducible benchmarking (`python3 -m devbench`).
- **Pillar 1 — Companion IPC DLL (`companion/src/dllmain.cpp`, `companion/src/offsets.hpp`, `docs/re-offsets.md`):**
  Dev-only MinGW-w64 x64 `xinput1_4.dll` proxy (loaded strictly inside DevBench's isolated per-run sandbox; never touches Steam's install folder or ships in NVR). Verifies 21 byte signatures in `NieRAutomata.exe` (`09854c2d45d9a72e66357e72f50cee379bb2eafe35b3d64e5e88f4eddc8613fa`), installs non-RWX near-trampoline call-site hooks at `0x75FF29` (simulation tick) and `0x743CF6` (pre-matrix camera commit), and exposes a JSON-over-newline TCP IPC server on `127.0.0.1:17920` for live phase/subphase jumps (`0x7613E0`), FastTravel (`0x358860`), player pose reset (`0x4F1720`), zero-sway camera lock, deterministic scripted motion (`still`, `orbit360`, `pan_lr`, `run_forward`), and live state/title/loading/fade introspection.
- **Pillar 2 — Persistent Isolated Runner & GPU Guard (`devbench/runner.py`, `devbench/gpu_guard.py`, `devbench/locations.py`, `devbench/nvr_ops.py`):**
  Reboot-proof state under `~/.local/state/nier-devbench/` (warm Proton 11.0 prefix, persistent DXVK/NVIDIA shader caches, disposable per-run save overlay copied read-only from real Steam saves, reflinked private launch workspace, headless Gamescope 3.17.0 + managed systemd user scopes, dedicated PipeWire null sink with strict teardown verification, automatic headless zero-GPU Steam management, state-driven title bootstrap, 1600×900 stall detection, NVML + `nvidia-smi pmon` GPU clock/throttle/competitor guard, and before/after protected-file SHA-256 integrity checks).
- **Pillar 3 — Persistent Vulkan Profiler & Multi-Zone Shader Auditor (`layers/devbench_prof.cpp`, `devbench/profiler.py`, `devbench/discover.py`, `devbench/nvr_counters.py`):**
  `VK_LAYER_LOCAL_nier_devbench` provides always-on lightweight frame/swapchain logging, unlimited repeatable per-location GPU timestamp bursts (fresh `VkQueryPool` per burst, zero residual ticks), Vulkan-spec 8× sample-shading audit, and on-demand lossless 2560×1440 swapchain PNG capture. Python analyzers classify all NieR passes (`R07`, `R08/DR`, `R09`, `R10`, `R11`, `X1`, `C1`, `C2`, `R12–R16`, `R17–R25`, `R26`, `R27`, `R29`, `R32_Motion`, `R32_Effects`, `R34–R49`, `R50`, `R53`, `Barriers`, `Gaps`), cross-reference observed shaders against `nier-vulkan-renderer` (`src/` & `bridge/shading/src/`), and collect per-zone NVR 3.1 activation/fallback counters.
- **Pillar 4 — Visual Diffs, Self-Contained HTML Reports & Unified CLI (`devbench/visual.py`, `devbench/report.py`, `devbench/ipc.py`, `devbench/cli.py`, `bin/devbench`):**
  Fast Pillow-only RGB MAE / RMSE / PSNR / max-delta metrics, 2× nearest-neighbor side-by-side comparison crops + 8× diff heatmaps, self-contained HTML multi-location scorecards, and a unified CLI.

## Curated & Live-Verified Locations (`config/locations.json`)

All 10 iconic zones are live-verified on real hardware (GTX 980 Ti, 2560×1440 High, Full 8× MSAA, FSR Off) with zero camera drift (`0.000000`) and clean ground placement:
`amusement_park`, `city_ruins_center`, `resistance_camp`, `city_ruins_crater`, `desert_center`, `flooded_city`, `forest_kingdom`, `pascals_village`, `abandoned_factory`, `bunker`.

## Quick Start

```bash
# Build native companion DLL + Vulkan profiler layer + Blood CLI binary (bin/devbench)
./build.sh

# Run Blood typecheck, lints, and native unit tests (88 tests)
blood check && blood lint && blood test --release

# Run Python reference & hardware integration tests
python3 -m unittest discover -s tests -v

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

# Multi-zone shader coverage discovery & Khronos VVL + SyncVal
./bin/devbench discover --build live-v31 --locations all
./bin/devbench vvl --build live-v31 --locations amusement_park,flooded_city,forest_kingdom,abandoned_factory

# Build / test NVR & generate self-contained HTML scorecard
./bin/devbench test-nvr
./bin/devbench build-nvr --name candidate-v32
./bin/devbench report ~/.local/state/nier-devbench/runs/<run-dir>
```

## Guardrails

- Never modifies `/home/flippy/.local/share/Steam/steamapps/common/NieRAutomata/`, real Steam saves, `/home/flippy/.local/share/nier-vulkan-2.1`, or `/home/flippy/Projects/nier-vulkan-renderer`.
- All persistent caches, warm prefixes, staged builds, and run outputs live under `/home/flippy/.local/state/nier-devbench/`.
