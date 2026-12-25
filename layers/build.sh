#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")"
includes=()
sysroot=/home/flippy/.cache/na-render.r0A5gU24/dev/usr/include
for dir in /usr/include "$sysroot"; do
    if [[ -r "$dir/vulkan/vk_layer.h" ]]; then includes+=(-I"$dir"); fi
done
if (( ! ${#includes[@]} )); then echo 'Missing Vulkan development headers' >&2; exit 1; fi
# Optional read-only structural shader matchers. No runtime NVR dependency.
renderer=${NVR_SOURCE:-/home/flippy/Projects/nier-vulkan-renderer}
if [[ -f "$renderer/src/distortion.hpp" && -f "$renderer/bridge/shading/src/packing.hpp" ]]; then
    includes+=(-I"$renderer")
fi
g++ -std=c++20 -O2 -Wall -Wextra -fPIC -shared -pthread -fvisibility=hidden \
    -Wl,-z,defs,-z,relro,-z,now "${includes[@]}" devbench_prof.cpp -o devbench_prof.so -l:libcrypto.so.3
