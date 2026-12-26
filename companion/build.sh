#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
if (( $# > 1 )) || [[ -n ${1:-} && $1 != --check ]]; then
    echo "Usage: $0 [--check]" >&2
    exit 2
fi
mkdir -p build
exec 8>>build/companion.lock
flock -x 8
work=$(mktemp -d "$PWD/build/.control.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT

# Blood 0.0.23 has a Windows IR target but no Windows static-library target.
# Link just the application and constant shards. The standalone executable's
# runtime, exception handlers, thread initializers and entry point stay out.
(
    cd core
    BLOOD_CPU=generic blood build --release --emit ir --target windows-x64 -o "$work/ir"
)
exports=ndb_camera,ndb_change_camera,ndb_pin,ndb_arrive,ndb_decode,ndb_reply
llvm-link "$work"/ir/*-shard_*.ll "$work"/ir/*-const_shard_*.ll |
    opt -passes='internalize,globaldce,default<O3>' --internalize-public-api-list="$exports" -o "$work/control.bc"
clang --target=x86_64-pc-windows-msvc -c -O3 -Wno-override-module -ffp-contract=off \
    "$work/control.bc" -o "$work/control.obj"

# Fail closed on new runtime dependencies, including compiler-generated
# calls from helpers that are no longer provably allocation and trap free.
llvm-nm --undefined-only --format=just-symbols "$work/control.obj" > "$work/imports"
while read -r symbol; do
    case "$symbol" in
        _fltused|cos|sin|hypot|remainderf|trunc|memcmp|memcpy|memset|ndb_decimal|ndb_travel_id|ndb_i64|ndb_f32|ndb_f64) ;;
        *) echo "Unexpected dependency in Blood companion core: $symbol" >&2; exit 1 ;;
    esac
done < "$work/imports"

if [[ ${1:-} == --check ]]; then
    # Recompile the same IR for the host to exercise the C layouts and
    # callbacks. The Blood suite separately inspects the final Windows PE.
    clang -c -O3 -Wno-override-module -ffp-contract=off "$work/control.bc" -o "$work/host.o"
    g++ -std=c++17 -O2 -Wall -Wextra -Werror tests/control.cpp src/codec.cpp \
        "$work/host.o" -o "$work/check"
    "$work/check"
fi

DEV=${DEV:-/home/flippy/.cache/na-render.r0A5gU24/dev}
target="$DEV/usr/x86_64-w64-mingw32"
export PATH="$DEV/usr/bin:$PATH"
export LD_LIBRARY_PATH="$DEV/usr/lib"
# Keep the C headers after libstdc++ so its include_next directives resolve.
# This MinGW uses POSIX threads. Link winpthreads statically too so the
# staging directory needs only the proxy DLL.
# MinGW derives a preferred image base from the output path. Use the same
# basename in each private build directory while keeping ASLR enabled.
src="$PWD/src"
(
    cd "$work"
    mingw=(x86_64-w64-mingw32-g++ -std=c++17 -O2 -Wall -Wextra -Werror
        -static-libgcc -static-libstdc++ -static '-Wl,--enable-stdcall-fixup,--no-insert-timestamp'
        -B"$target/bin" -idirafter "$target/include" -L"$target/lib")
    # Keep both native translation units reusable across Blood changes.
    # Always relink the freshly checked Windows callback object.
    for name in dllmain codec; do
        bash ../../../tools/cache-cxx.sh "$name" "$src/$name.cpp" "${mingw[@]}" -shared
    done
    "${mingw[@]}" -shared ../dllmain.o ../codec.o control.obj "$src/xinput1_4.def" \
        -o xinput1_4.dll -lws2_32 -lkernel32 -luser32
    if [[ ${1:-} == --check && -n ${DEVBENCH_TEST_WINE:-} ]]; then
        "${mingw[@]}" "$src/../tests/control.cpp" ../codec.o control.obj -o check.exe
        bash "$src/../tests/windows.sh" "$DEVBENCH_TEST_WINE"
    fi
)
mv -f -- "$work/xinput1_4.dll" build/xinput1_4.dll
