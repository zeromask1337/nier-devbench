#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

DEV=${DEV:-/home/flippy/.cache/na-render.r0A5gU24/dev}
target="$DEV/usr/x86_64-w64-mingw32"
export PATH="$DEV/usr/bin:$PATH"
export LD_LIBRARY_PATH="$DEV/usr/lib"
mkdir -p companion/build
# Keep the C headers after libstdc++ so its include_next directives resolve.
# This MinGW uses POSIX threads. Link winpthreads statically too so the
# staging directory needs only the proxy DLL.
x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -Werror -shared \
    -static-libgcc -static-libstdc++ -static -Wl,--enable-stdcall-fixup \
    -B"$target/bin" -idirafter "$target/include" -L"$target/lib" \
    companion/src/dllmain.cpp companion/src/xinput1_4.def \
    -o companion/build/xinput1_4.dll -lws2_32 -lkernel32 -luser32
