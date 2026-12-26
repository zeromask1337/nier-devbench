# DevBench companion

The Blood core owns the flat request grammar, command validation, JSON replies,
camera paths, arrival stability and pose correction decisions. The MinGW adapter
owns the XInput ABI, engine signatures and object lifetimes, Windows APIs, thread
synchronization and sockets. It also supplies the existing table of static
transporter keys and locale-independent numeric conversion. Only copied values
and bounded byte buffers cross the interface in [control.hpp](src/control.hpp).

## Build and test

Run the following from the DevBench repository root on x86-64 Linux. The build
requires Blood 0.0.23, a matching set of LLVM tools (`clang`, `llvm-link`, `opt`
and `llvm-nm`), and the existing MinGW-w64 development tree. Override `DEV` to
select another compatible MinGW tree. The checks also need `g++` and
`llvm-readobj`.

```bash
./companion/build.sh
(cd companion/core && blood check && blood lint && blood test --release)
BLOOD_NO_VERDICT_CACHE=1 blood test --release src/companion_build_tests.blood
```

The root companion test calls `./companion/build.sh --check`. It recompiles
the optimized core IR for the Linux host and exercises the C interface with
bounded requests, malformed input, motion transitions and exact JSON replies.
The build then links the Windows DLL and the test checks its sections, imports
and exported XInput ordinals. The root test skips if MinGW or `llvm-readobj` is
unavailable. The explicit `--check` build requires the toolchain. These tests run
without launching Steam or the game and do not exercise live engine calls.

To also execute the Windows x64 callbacks and load the final DLL, set
`DEVBENCH_TEST_WINE` to an absolute Wine executable path with a sibling
`wineserver`. This check runs in a temporary home and prefix without a
display or inherited game flags. It uses a different filename for the
proxy so the built-in XInput library cannot satisfy the load.

```bash
DEVBENCH_TEST_WINE="/path/to/bin/wine" ./companion/build.sh --check
```

## Windows build boundary

Blood 0.0.23 can emit Windows LLVM IR but has no Windows static-library target.
[build.sh](build.sh) asks Blood for Windows x64 IR, links the application and
constant modules, and lets LLVM retain only the named C callbacks and their
dependencies. [main.blood](core/src/main.blood) keeps those callbacks reachable
for IR generation. The Windows executable entry point and runtime initialization
stay out of the DLL. The build checks the resulting COFF object's undefined
symbols before linking. The DLL is published by rename only after the build
succeeds.

Keep callbacks free of heap ownership, TLS and host process initialization. They
run on foreign threads and use Blood's `@c_fn(..., signal_safe: true)` calling
boundary. A violated runtime invariant here can trap the host process. Check
every externally supplied size, offset and numeric range explicitly. Any
compiler update needs a fresh review of the IR modules, import set and PE tests.

The decoder accepts one newline-terminated request per connection. The socket
limit is 8192 bytes including the newline. Parsing decodes escapes in place and
uses a bounded field table on the sole socket thread. Copy all input spans
before the buffer is reused for output. Formatting returns zero on overflow so
the adapter never transmits a partial JSON reply.
