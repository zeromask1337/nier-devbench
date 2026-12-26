# DevBench Blood migration at a3263e3

This page records the first migration and its original measurements. The [full Blood port](blood-native.md) supersedes this snapshot.

The CLI and Linux host services run entirely in Blood. The Vulkan layer and Windows companion each compile a Blood core into the existing native binary. The local branch `compute-wins/blood-migration` starts at `d624b62481b589908565d59b4d66821b7949fe97`. It can be reviewed independently of the earlier compute proposals.

The migration covers about **79% of production source lines**. The count includes 9,864 lines in the three Blood source directories and 2,653 lines in the C++ sources, headers and Windows export definition. It excludes tests, build scripts and generated files. The later port replaces the remaining application code and treats the export definition as linker metadata.

## Where the compute went

The following ranks reflect time and memory saved per operation, how often the operation runs, and the risk of a behavior change. A large percentage on a rare request may save little time overall.

| Rank | Change | Win | Risk | Reason |
| --- | --- | --- | --- | --- |
| 1 | Share immutable pipeline records and pool event storage. Stream burst output through Blood. | High | Medium | Saves about 101 ms of CPU and 47 MiB of peak memory in the detailed fixture. Pipeline lifetime and event ordering matter. |
| 2 | Reuse unchanged Vulkan and Windows C++ objects. | High | Low | Saved 6.81 CPU seconds in a repeat build. The cache checks the preprocessed source, flags, tools and object bytes. |
| 3 | Convert swapchain pixels in 16,384-pixel chunks. | Medium | Low | Saves 12–28 ms per 1440p capture and avoids allocating a second frame-sized output string. |
| 4 | Encode up to eight frame samples in one call. | Medium | Medium | Saves 13.64 ms over 20,000 simulated presents. Frame zero, each eighth frame, burst completion and shutdown flush the log. |
| 5 | Preserve the running CLI on a no-change build. | Medium | Low | Prevents a concurrent rebuild from invalidating the renderer guard and wasting a test run. A changed CLI needs the existing benchmark lock. |
| 6 | Move companion parsing, replies, camera motion and arrival checks into Blood. | Low | High | Saves about 0.16 microseconds per decoded request. The Windows build depends on the compiler's IR layout and the ABI across two toolchains. |
| 7 | Replace the C host bridge with direct POSIX and dynamically loaded NVML, X11 and XTest bindings. | Low | Medium | Removes the extra C compilation and resolves entry points once per connection. Runtime savings were not isolated. |

## CPU and memory measurements

The local handoff contains the fixtures, reproduction commands and raw results. The following values are medians after one warm-up per variant and seven interleaved pairs. The fixture timed a single thread with `CLOCK_THREAD_CPUTIME_ID` and sampled each process's `VmHWM`. Peak memory includes the fixture and its input. These figures measure host-side work on synthetic inputs. They exclude driver time, GPU work, game performance and saved renderer runs.

| Synthetic operation | Baseline CPU | Migrated CPU | Baseline peak | Migrated peak |
| --- | ---: | ---: | ---: | ---: |
| 24 frames × 48 passes × 32 detailed draws | 129.258 ms | 27.972 ms | 64.60 MiB | 17.65 MiB |
| 20,000 frame records | 38.267 ms | 24.630 ms | 5.98 MiB | 4.65 MiB |
| 2560×1440 BGRA8 capture | 15.378 ms | 3.214 ms | 30.36 MiB | 18.58 MiB |
| 2560×1440 packed 10-bit capture | 34.155 ms | 6.337 ms | 40.83 MiB | 18.67 MiB |

The detailed fixture destroyed its 128 mock pipelines before publication. Recording fell from 22.50 to 4.39 ms and draining fell from 106.47 to 23.65 ms. The total is the median of each trial's sum. The design changes and the language change were measured together. This experiment cannot attribute the gain to Blood alone.

The two capture formats, event and shader CSV files, sample audit and completion markers matched byte for byte. Metadata matched after excluding PID. The frame test checked row counts, sequence and counters since wall timestamps vary. A second fixture exercised five timestamp periods, counter rollover, unavailable timestamps and more shader uses than fit in one batch.

The Linux companion harness compared 160,204 synthetic non-camera request outcomes and 40,000 scripted camera poses. It found no differences. Twelve alternating trials of 120,000 decodes gave median process CPU of 41.345 ms and 21.832 ms. This excludes sockets, Windows execution and engine work.

## Frame pacing and tradeoffs

On the GPU, the 64×64 DevBench fixture used a FIFO swapchain, a queue wait after each present, 21 bursts and one capture per trial. A separate steady clock measured 377 frame intervals per run. Each comparison used a warm-up followed by five interleaved pairs. The values below are medians of per-run percentiles.

| Check | Baseline p50 | Migrated p50 | Baseline p99 | Migrated p99 |
| --- | ---: | ---: | ---: | ---: |
| Frame intervals | 6.930 ms | 6.931 ms | 7.677 ms | 7.775 ms |
| Repeat with extra timing around present | 6.925 ms | 6.922 ms | 7.744 ms | 7.732 ms |

The two runs gave different directions for the tail. No consistent frame-pacing improvement was demonstrated. In the follow-up the median ordinary present call took 51.74 versus 43.93 µs, while the call that completed a burst took 156.91 versus 155.89 µs. Its p95 rose from 194.96 to 211.78 µs. Serialization still runs synchronously at the end of a burst. Large bursts can still stall that frame.

The Vulkan library grew from 244,376 to 1,032,672 bytes on disk with the embedded runtime. Its only public symbol is the Vulkan loader negotiation entry point. The library remains mapped until process exit so worker thread cleanup cannot jump into unloaded code. Each burst retains a single copy of each used pipeline, a query pool and the recorded event data. Only the transfer and output buffers have fixed batch sizes.

With Blood's compiler cache already warm, a full build with fresh C++ objects used 10.281 CPU seconds. An immediate repeat took 3.466 CPU seconds. Both builds produced byte-identical CLI, layer and DLL files. These are two observations on the same migrated revision. Compiler caches and host load affect absolute cost. No cold-build speedup over the original toolchain is implied.

## Compatibility and validation

- The CLI links directly to libc. It calls optional drivers via typed dynamic entry points. File identity, symlink behavior, descriptors and failure paths have offline tests.
- The Vulkan adapter owns dispatch, synchronization, command buffer and resource lifetime, the draw-time recording path and optional renderer matchers. A generated header defines the Blood boundary. The adapter passes at most 64 events and 64 shader uses per batch. Only completed output has a `.done` marker.
- The [Windows companion](../companion/README.md) keeps the native XInput exports, engine addresses, loader, synchronization, sockets, and numeric conversions. Blood 0.0.23 emits Windows LLVM IR. LLVM retains six C callbacks, checks dependencies and links through MinGW. Compiler upgrades require another ABI check.
- The release suites passed 133 root tests, 13 profiler tests and 4 companion tests with the verdict cache disabled. The root suite included the real Vulkan workload with synchronization validation, the hard-link request protocol, the 8× sample audit and exact red pixels. Three Python agent tests, build-cache tests and ShellCheck also passed. Root lint still reports the baseline three warnings and seven advisories. Both nested packages have clean lint.
- The Windows x64 callback tests and a load/unload of the proxy with game integration disabled passed under Wine 11 in a disposable prefix. The PE checks covered all seven XInput ordinal mappings, imports, ASLR, NX and section permissions. Native Windows and a live Steam game session remain untested. No game FPS, GPU utilization or in-game RAM reduction is established.

Follow the [build and test instructions](../README.md#quick-start) to rebuild all three packages. To compare gameplay, use DevBench's isolated session workflow and verify each command receipt. Keep the same renderer, settings, location and motion across the comparison. Check the game integration and high-percentile frame times before using this migration as a performance baseline.
