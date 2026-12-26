# DevBench in Blood

All three shipped applications now use Blood for their implementation. The
local stack starts at `a3263e3`, the [previous migration](blood-migration.md).

| Component | Production Blood files | Role |
| --- | ---: | --- |
| Linux CLI | 19 | Runs sessions, renderer commands, evidence checks and analysis |
| Linux Vulkan profiler | 18 | Negotiates with the loader, records timestamps and produces captures and audits |
| Windows x64 proxy | 11 | Forwards XInput, handles IPC and runs game callbacks |

This counts non-test source files in `src`, `layers/src`, `companion/core/src`
and `companion/src`. The last directory holds an ordinal map. Production
contains no application C or C++. The build still uses shell scripts, linker
metadata, the compiler runtimes and operating system APIs. External ABI tests
use C++ clients. The optional agent integrations use Python, JavaScript and
TypeScript. Those files remain outside the three applications.

## Review order and risk

1. **Vulkan profiler** on `compute-wins/blood-vulkan`. High compute impact and
   high risk. The Vulkan loader, driver callbacks, resource lifetimes and
   synchronization now depend on Linux x86-64 ABI layouts.
2. **Windows companion** on `compute-wins/blood-windows`. High disk savings,
   unmeasured runtime benefit and high risk. Engine callbacks and thread
   coordination still need validation on the supported host.
3. **Windows object reuse** on `compute-wins/blood-llvm-cache`. Medium
   compute impact and low risk. Cached objects are checked before reuse,
   with import checks and the MinGW link retained on every build.
4. The integration branch `compute-wins/blood-native` adds these results and
   updates the build instructions. See the [quick start](../README.md#quick-start).

## Measurements against the previous Blood and C++ build

The fixtures ran on Linux x86-64 with an i5-11400F and Blood 0.0.23. The
reported CPU and memory figures are medians after one warm-up pair and five
alternating measured pairs. Lower values are better. Results are specific to
these workloads and include the implementation changes made during the port.

| DevBench fixture | Previous | Blood |
| --- | ---: | ---: |
| Record and publish 24 detailed frames, thread CPU | 35.70 ms | 28.83 ms |
| Same recorder process, peak RSS | 17,988 KiB | 10,064 KiB |
| Idle profiler, one worker | 7.91 ns/draw | 11.66 ns/draw |
| Idle profiler, four workers | 103.78 ns/draw | 11.73 ns/draw |
| Active pass-level profile, one worker | 27.66 ns/draw | 26.81 ns/draw |
| Active detailed profile, one worker | 107.82 ns/draw | 74.51 ns/draw |

The direct recorder fixture used 48 passes per frame, 32 draws per pass,
128 pipelines, mock GPU timestamps and tmpfs. The recorder retains one
snapshot per used pipeline and a compact record per timestamp pair. Files
matched for 38,016 events, 73,728 shader rows, the audit and completion
marker. Metadata matched after checking each process ID. All 76,032 queries
were present. This test bypasses the Vulkan loader.

The separate driver fixture called the real shared library through Vulkan
layer negotiation. Timing sums worker CPU time and divides by total draws.
With logging armed between bursts, counters are split over cache lines by
command buffer. This helped concurrent workers and added **3.75 ns per
draw with one worker**. When disabled, the layer returns the next driver's
entry point directly. The active tests repeat one drawing command in a
single pass for 100,000 ordinary or 16,000 detailed draws. They exclude pass
end and file publication. This favors batching. Pipeline changes, competing
command buffers and shorter passes may reduce the benefit.

A separate 64×64 Vulkan workload on a private X11 server recorded 377
intervals per run, with FIFO presentation and a queue wait on every frame.
The median of five per-run p99 intervals was 3.236 ms before and 3.219 ms
after. The p50 moved from 0.165 to 0.168 ms. This does not establish a
frame-pacing improvement. No live game FPS or game memory was measured.

The Windows DLL shrank from 3,674,773 to 267,943 bytes on disk. The Vulkan
layer grew from 1,032,672 to 1,170,296 bytes. File sizes do not measure
resident memory.

### Repeat builds

The full release build ran in three Git archives using two Blood jobs.
After a warm-up for each revision, three runs per revision rotated the
starting order. CPU seconds include child processes. Each build produced
identical bytes across repeats, and the two Blood versions matched each
other for the CLI, layer and DLL.

| Build | Median CPU | Median elapsed |
| --- | ---: | ---: |
| Previous mixed build | 4.152 s | 3.540 s |
| Blood without Windows object reuse | 6.078 s | 5.350 s |
| Blood with Windows object reuse | 2.746 s | 2.012 s |

The final build used 33.9% less CPU than the mixed baseline. The LLVM
cache saved 54.8% compared with the same port rebuilding that object on
every invocation. These figures apply to unchanged inputs. A change to
Windows IR still requires compilation.

## What to check when changing the native interfaces

- **Linux ABI.** All 68 device hooks use the Linux x86-64 calling convention.
  Only the negotiation entry point is public. The linker reserves a private
  zero-filled registry and keeps runtime callbacks mapped until process exit.
  The most frequent callbacks use Blood's `signal_safe` entry convention
  to avoid per-call runtime setup. Keep those paths allocation-free, with
  valid fixed-width arguments. Fall back through the ordinary guarded entry
  before touching managed state. A trap in the fast entry can terminate the
  host. New Vulkan layouts and compiler updates require another ABI check.
- **Draw order.** The first active device has a dedicated dispatch slot.
  Other devices use the locked registry. Each device flushes deferred counts
  before changing command, resource, frame or recording state. A detailed
  burst issues the driver timestamps immediately and batches at most 256
  draw records. Only eligible, reset, single-view, one-shot command buffers
  can use that path. Reset and destruction release retained query pools.
- **Shader tags.** The layer classifies SPIR-V without renderer headers or
  modifying application memory. Keep the two pinned distortion digests and
  operand rules in [vk_matcher.blood](../layers/src/vk_matcher.blood) and
  the probe reader in [vk_probe.blood](../layers/src/vk_probe.blood) aligned
  with any future renderer changes.
- **Windows ABI.** The [companion notes](../companion/README.md) describe
  the checked IR transformation, compiler requirements and temporary Wine
  prefix. The build rejects unrecognized IR or unexpected imports. The
  Windows runtime still depends on the verified executable layout.

## Validation scope

The release suites passed 133 CLI tests, 26 layer tests and 10 companion
tests with the verdict cache disabled. The root suite exercised the headless
Windows test. The separate private-display run exercised 21 Vulkan bursts
with synchronization validation, exact red pixels, shader IDs, query counts
and the 8× sample audit. The mock checks covered 72 ABI and failure cases,
repeated device destruction, dispatch-key reuse and concurrent recording.
The host probe matched 59,841 finite numeric outputs. The Windows test
checked loading, XInput forwarding and rejection of an unsupported host.
A native Windows session and the supported game's callbacks remain untested.

The root linter reports the same three warnings and seven advisories as
before. The profiler linter is clean. The companion linter reports nine
copy-related advisories. ShellCheck and the CLI publication, Windows cache
and agent integration tests passed.

The standard renderer suite ran through DevBench and verified against
clean revision `292991e7b97c0b441c50f10229f2134b193a6cd7`. The separate
`--gpu` attempt failed on a Vulkan device-memory allocation. The optional
`--dxvk` suite did not run. No renderer candidate or Steam session was
created. The local review package records the evidence IDs.
