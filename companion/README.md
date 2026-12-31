# DevBench companion

The production Windows x64 proxy is written in Blood. Its only source outside
[core/src](core/src) is the [XInput ordinal map](src/xinput1_4.def) used by
the linker. MinGW supplies the Windows import libraries, CRT and linker.
The C++ files under [tests](tests) are independent ABI consumers used only
by `--check`.

## Build and test

From the DevBench repository root on x86-64 Linux or ARM64 macOS, use Blood 0.0.24, a
matching set of LLVM tools (`clang`, `llvm-link`, `opt`, `llvm-nm`), and the
MinGW-w64 x64 compiler. The script uses `$DEV/usr/bin` when it contains
that compiler (default `DEV=$HOME/.cache/na-render.r0A5gU24/dev`). Otherwise
it finds `x86_64-w64-mingw32-gcc` on `PATH`, including Homebrew installations.
The checks also use host `g++` and `llvm-readobj`.

```bash
./companion/build.sh
(cd companion/core && export BLOOD_TOOLCHAIN=0.0.24 && blood check && blood lint && blood test --release)
BLOOD_TOOLCHAIN=0.0.24 BLOOD_NO_VERDICT_CACHE=1 blood test --release src/companion_build_tests.blood
```

To compare all CPU patch sites and target fingerprints with a local stock
Steam executable, run this optional read-only check. It requires the exact
SHA-256 recorded in [offsets.blood](core/src/offsets.blood).

```bash
(cd companion/core && BLOOD_TOOLCHAIN=0.0.24 BLOOD_NO_VERDICT_CACHE=1 \
  DEVBENCH_TEST_CPU_IMAGE=/path/to/NieRAutomata.exe blood test --release src/cpu_tests.blood)
```

The build checks the package sources, build scripts, export map, settings,
compiler and object digest before reusing a COFF object. If a source edit
emits the same Windows IR, the IR digest can still avoid recompiling it.
Import validation and the DLL link run every time. The `--check` option
always regenerates IR for the independent callback checks. Use
`DEVBENCH_FORCE_REBUILD=1 ./companion/build.sh` to bypass both reuse checks.
Run `./tests/windows-build.sh` from the repository root to test reuse,
invalidation and failed compilation. Keep `tools/build-cache.sh` alongside
the component directories when exporting them separately.

The root companion test calls `./companion/build.sh --check`. It recompiles
the portable callbacks for the host from the same Windows IR and checks the
C layouts, malformed input, motion transitions and exact JSON replies. It
also inspects the final DLL's sections, imports and exported XInput ordinals.
The root test skips if MinGW or `llvm-readobj` is unavailable, except when
Wine testing was explicitly requested.

To check the Windows callbacks and DLL, supply MinGW `g++` and set
`DEVBENCH_TEST_WINE` to a Wine executable with a sibling `wineserver`.

```bash
DEVBENCH_TEST_WINE="/path/to/bin/wine" ./companion/build.sh --check
```

The Windows check uses a temporary home, private runtime directory and
prefix without a display or inherited game flags. On a Linux Steam host,
`DEVBENCH_TEST_WINE="$HOME/.local/share/Steam/steamapps/common/Proton 11.0/files/bin/wine"`
selects the Proton Wine binary. The Windows test client feeds 250,001
synthetic ticks through the real CPU queue, writer thread and stop/start
commands. The test checks all four CSV headers, row order and rollover
every 80,000 rows. Mock D3D11 objects exercise texture and depth-copy
callbacks, bounded storage and repeated snapshots. Python 3 checks the JSON.
The fixture entry points are excluded from the shipping DLL.

The client loads the DLL under a distinct filename, checks
lazy XInput lookup and confirms that the enabled proxy rejects the synthetic
test host before opening a listener. These tests run without Steam or the
game. The separate [FX SteamOS smoke test](../docs/fx-steamos-smoke.md)
exercises the installed proxy, both callbacks and the loopback protocol on
the supported Steam image under Proton ARM64EC/FEX.

## Windows build boundary

Blood 0.0.24 emits Windows LLVM IR for executables. [main.blood](core/src/main.blood)
keeps the DLL and test entry points reachable during IR generation.
[build.sh](build.sh) drops the standalone process initializer, resolves the
compiler's MSVC fallback names for the GNU linker, and reserves aligned
zero-filled storage for the slots in [windows.blood](core/src/windows.blood).
LLVM retains the XInput and loader entry points, their callbacks, compiler
TLS and trap routines. The build checks the IR layout and undefined COFF
symbols before linking. It publishes the DLL by rename after successful checks.

Check external sizes, offsets and numeric ranges before use. A failed runtime
invariant can trap the host process. Review the IR, imports and PE checks
again before changing compilers.

## Runtime boundaries

The default path forwards XInput only. An explicit IPC port or
`DEVBENCH_ENABLE=1` starts the worker. [guard.blood](core/src/guard.blood)
validates the image against [offsets.blood](core/src/offsets.blood) and checks
the signatures again before installing the selected calls. The default pair
measures inclusive scene time and controls the camera. [CPU profiling](../docs/cpu-profiling.md)
adds 13 gameplay calls, four [D3D11 texture and depth-copy sites](../docs/rt-telemetry.md)
and 12 timing sites only when
`DEVBENCH_CPU_PROFILE=1`. The latter cover replay, full GC, seven state flush
callers, two job dispatches and one completion wait. The generated stubs
preserve the stack. The build's `--check` verifies Win64 unwind records
for the compiled phase and resource callbacks.

The installer collects handles before suspending any peer. It synchronizes
each suspension with `GetThreadContext` and checks for instruction pointers
inside displaced sequences. It then uses `NtGetNextThread` on this process
to confirm the same set of thread IDs without repeating a heap-allocating
snapshot while peers are paused. A mismatch resumes the entire set before
retrying, up to eight attempts. Missing iterator support, repeated acquisition
failures or changed signatures leave the game unpatched. The Wine fixture
checks rejection of an incomplete set and resumption of a real worker.

[Phase counters](core/src/cpu_phases.blood) aggregate across threads between
scene publications. A MainDraw job also contributes to worker time. The
flush gate counts all seven callers with one shared atomic counter, timing
the first and every 64th call thereafter. Unsampled calls count on entry.
Sampled calls count on completion along with their measured duration.
The sampled total has no extrapolation. These aggregates appear in live
profile stats and in the extended CSV when `DEVBENCH_CPU_SLICES=1`.
The original CSV and native `hap_ms` remain unchanged.

The single socket worker accepts one newline-terminated request per loopback
connection, up to 8192 bytes including the newline. It decodes escapes in
place, reuses bounded scratch storage, copies commands before reusing the
buffer, and discards an overflowing response. Only the game callbacks follow
engine pointers. The worker can sample fixed phase storage when ticks stop.
A queued request times out after two seconds. A request already running
finishes on the simulation thread and is never retried automatically.
