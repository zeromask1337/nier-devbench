#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
includes=()
libs=()
sysroot=/home/flippy/.cache/na-render.r0A5gU24/dev/usr/include
for dir in /usr/include "$sysroot"; do
    if [[ -r "$dir/vulkan/vk_layer.h" ]]; then includes+=(-I"$dir"); fi
done
if (( ! ${#includes[@]} )); then echo 'Missing Vulkan development headers' >&2; exit 1; fi
# Optional read-only structural shader matchers. No runtime NVR dependency.
renderer=${NVR_SOURCE:-/home/flippy/Projects/nier-vulkan-renderer}
if [[ -f "$renderer/src/distortion.hpp" && -f "$renderer/bridge/shading/src/packing.hpp" ]]; then
    includes+=(-I"$(realpath "$renderer")")
    # The optional distortion matcher calls OpenSSL directly.
    libs+=(-l:libcrypto.so.3)
fi
# Keep one self-contained layer. The generated header checks the C layout of
# every record, and only the Vulkan loader entry point is public.
mkdir -p build
exec 8>>build/layer.lock
flock -x 8
work=$(mktemp -d build/telemetry.XXXXXXXX)
trap 'rm -rf -- "$work"' EXIT
blood build telemetry --release --emit staticlib --rt-prefix db_runtime \
    --emit-header "$work/telemetry.h" -o "$work/telemetry.a"
# Cache only the Vulkan adapter. Preprocessing in the staging directory
# gives the generated header a stable name. Any change in C++ code, the
# generated ABI, headers, compiler or flags invalidates the object.
flags=(-std=c++20 -O2 -Wall -Wextra -fPIC -pthread -fvisibility=hidden)
(
    cd "$work"
    bash ../../../tools/cache-cxx.sh adapter ../../devbench_prof.cpp g++ "${flags[@]}" -I. "${includes[@]}"
)
# A driver thread can outlive a Vulkan instance. Keep the embedded runtime's
# pthread exit callbacks mapped until process exit.
g++ -shared -pthread -Wl,-z,defs,-z,relro,-z,now,-z,nodelete,--exclude-libs,ALL \
    -Wl,--version-script=layer.map build/adapter.o "$work/telemetry.a" "${libs[@]}" -o "$work/devbench_prof.so"
mv -f -- "$work/devbench_prof.so" devbench_prof.so
