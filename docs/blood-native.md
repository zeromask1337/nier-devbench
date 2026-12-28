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
5. **Idle draw fix** on `compute-wins/blood-idle-draw`. Medium overall
   compute impact and medium risk. The [follow-up](#idle-draw-fix) removes
   the one-worker regression and adds a checked LLVM step to the layer build.
6. **Layer archive reuse** on `compute-wins/blood-layer-reuse`. High impact
   for [unchanged layer builds](#layer-archive-reuse) and low risk. It
   preserves the optimized library and removes the repeat-build overhead.
7. **Forced layer builds** on `compute-wins/blood-forced-build`. Medium
   impact and low risk. The [idle lookup build](#forced-layer-builds)
   now links only the Blood IR file that defines the callback.
8. **Windows source checks** on `compute-wins/blood-companion-reuse`.
   High repeat-build impact and low risk. Verify the COFF object before
   requesting IR. The import check and DLL link still run.
9. **CLI reuse** on `compute-wins/blood-final`. High repeat-build impact
   and medium risk. [The build](#release-build-reuse) checks the package
   store and system link inputs before skipping compilation.

## Original port measurements against the previous Blood and C++ build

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
command buffer. The original port helped concurrent workers and added
3.75 ns per draw with one worker. The [idle draw fix](#idle-draw-fix)
addresses that regression. When disabled, the layer returns the next driver's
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

## Idle draw fix

The original Blood build called several helpers and the compiler atomic
library on each draw between profiling bursts. The fix compiles the lookup
as one small function. Direct draws supply their counter offset up front.
The loader still checks the device key with acquire ordering. Every counted
call still performs a relaxed atomic increment, even when command buffers
share a cache line. Frame collection and active recording are unchanged.

The same mock driver and original library binaries ran alongside the fix.
All six run orders rotated twice per block, with three blocks and one
warm-up round per block. Each cell is the median of 36 measurements, in
worker CPU nanoseconds per call. Workers were pinned to logical CPUs 2–5.
One worker made a million calls. Four workers made 500,000 calls each.

| Idle operation | Mixed `a3263e3` | Blood `32c60db` | Fixed | CPU saved vs. Blood |
| --- | ---: | ---: | ---: | ---: |
| Draw, one worker | 8.22 | 11.60 | 7.33 | 36.8% |
| Draw, four workers | 102.62 | 12.75 | 7.59 | 40.4% |
| Indexed draw, one worker | 8.53 | 12.34 | 7.81 | 36.7% |
| Indexed draw, four workers | 88.84 | 13.11 | 8.04 | 38.7% |

The fixed one-worker draw beat the mixed build in 33 of 36 rounds and
the initial Blood build in 35. Timing varies with clocks and system load.
The disabled control still returned the downstream driver pointer directly.
Pass-level and detailed burst outputs matched after validating and removing
process IDs, with 8 and 32,008 timestamps respectively. These fixtures
measure profiler overhead. No live game frame rate was measured.

The [layer build](../layers/build.sh) uses LLVM to inline the two compiler
atomics in the lookup. It checks the signature, operation widths, ordering
and dependencies before linking. Blood 0.0.23 and LLVM 23.1.5 were tested.
An incompatible compiler can stop the build. Run [the idle regression
test](../tests/idle.sh) after compiler updates. It checks missed lookups,
four simultaneous writers on one counter line, concurrent frame drains,
cache reuse, corrupted objects and rejection of changed memory ordering.

The extra object is cached under `layers/build`. With warm compiler caches,
five rotating trials measured median CPU costs of 0.400 s for the previous
layer build, 0.462 s for the fixed build with reuse and 1.314 s when forcing
the lookup to recompile. Both fixed paths produced identical shared libraries.
The next change addresses the 62 ms difference in that run.

## Layer archive reuse

Blood still prelinked and archived the Vulkan layer when all 53 compilation
units were cached. [The build script](../layers/build.sh) now reuses the
2.26 MiB static archive and the idle lookup object independently. It checks
the package sources, build script, compiler settings, CPU features, toolchain
and cached file digests. The symbol check and final link run on every build.
Source changes invalidate the cache. A damaged artifact is rebuilt separately.
Unrecognized tool dependencies and custom compiler or standard library
paths can disable reuse. To force both steps, remove
`layers/build/{profiler,idle}.key` before rebuilding.

The same three builds ran in all six orders twice on this host with two
Blood jobs and warm compiler caches. These are medians of 12 unchanged
standalone layer builds per revision after warm-up. CPU includes child
processes. Compare revisions within this run because host conditions varied
between runs.

| Layer build | CPU | Elapsed |
| --- | ---: | ---: |
| Before the idle fix, `32c60db` | 274.7 ms | 225.1 ms |
| Idle fix, `4f0e93b` | 317.8 ms | 256.4 ms |
| Idle fix with archive reuse | 75.1 ms | 68.0 ms |

Archive reuse saved 76.4% of CPU time versus the idle fix alone. Four
alternating trials with the layer cache keys removed measured about 968 ms
of CPU time for both versions. All libraries built with the draw fix matched
byte for byte. [The regression test](../tests/idle.sh) exercises concurrent
repair, source discovery, symbol checks and failed links.

## Forced layer builds

Blood 0.0.24 emits `db_idle_ir` and its inline helpers together. The
[layer build](../layers/build.sh) finds that file by the function definition
before invoking LLVM. This avoids linking the rest of the program just to
discard it. A missing or ambiguous definition stops the build. The ABI,
atomic ordering and import checks still run on a newly compiled object.
If a future compiler splits out a required helper, review the emitted IR
and run [the idle regression test](../tests/idle.sh) before updating the build.

Removing both layer keys forced the archive and lookup to rebuild with
two Blood jobs and warm compiler caches. These are medians from 12 pairs
with alternating order. Both inputs and the linked library matched byte
for byte on every run.

| Forced layer build | CPU | Elapsed |
| --- | ---: | ---: |
| All program inputs, `09fa2d2` | 979.6 ms | 753.7 ms |
| Only the lookup file | 833.4 ms | 611.1 ms |

The change saved 14.9% of CPU time and 18.9% of elapsed time. Unchanged
builds stayed near 78 ms of CPU time. In four additional pairs with empty
Blood caches, each build compiled 53 units. Elapsed time improved in only
two pairs, so a first-build speedup remains unproven.

## Release build reuse

The [build scripts](../build.sh) share [source and tool checks](../tools/build-cache.sh).
Content hashes include newly discovered Blood files and manifests. The
Windows and layer builds also check exports or link the current linker
metadata. A changed Windows source can still reuse the COFF object if it
emits identical IR. The independent `--check` fixture always regenerates IR.

The CLI checks its locked package sources, compiler and shared libraries,
CPU flags, Clang search paths, startup objects and Linux link libraries.
A separate build lock serializes competing CLI builds. Even after a forced
compile, an identical binary keeps its inode. Replacing a different one
still requires the benchmark lock. A failed replacement leaves the old
cache record in place.

Run `DEVBENCH_FORCE_REBUILD=1 ./build.sh` to force all three compiler
steps, or set it on an individual component build. This leaves Blood's
own caches intact. Forced builds skip creating cache keys. The next
ordinary build checks the new bytes against the previous keys and may
compile again. A new COFF timestamp alone can trigger a companion rebuild
even when the DLL is identical. Use an ordinary first build to populate
the caches.

The scripts rebuild on missing inputs, unsupported library paths or
incomplete tool checks. The CLI shortcut uses the Blood
0.0.24 package store layout and GNU find with `-files0-from`. Review the
dependency checks when changing compiler or linker configurations.

On the i5-11400F with two Blood jobs and warm compiler caches, the
three versions ran in all six orders twice. The table shows medians
over 12 unchanged release builds per version. CPU includes child processes.
Peak RSS is the largest individual process in each build, so it excludes
the combined memory of concurrent workers.

| Whole release build | CPU | Elapsed | Peak process RSS |
| --- | ---: | ---: | ---: |
| Previous build, `431c775` | 1,848.9 ms | 1,178.6 ms | 265.6 MiB |
| Windows source checks, `dafab30` | 1,093.9 ms | 703.2 ms | 265.1 MiB |
| Windows and CLI reuse | 195.5 ms | 164.7 ms | 55.2 MiB |

Every build relinked both libraries. The CLI, Vulkan layer and Windows
DLL matched the previous revision byte for byte. These savings apply
to the release build with unchanged inputs.

Forcing all three products in separate exports took 4.22 s before and
4.04 s after in four alternating pairs. A second test alternated the
build scripts in one directory for six pairs to control for per-checkout
compiler state. The respective medians were 3.98 s and 4.00 s elapsed,
with 4.86 s of CPU time for each. The two tests do not establish a
consistent speedup for forced recompilation.

## What to check when changing the native interfaces

- **Linux ABI.** All 72 device hooks use the Linux x86-64 calling convention.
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

## Validation of the original native port

These results describe the port before the
[workflow and cache changes](../README.md#budget-a-benchmark).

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
