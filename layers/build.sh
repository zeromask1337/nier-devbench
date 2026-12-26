#!/usr/bin/env bash
# Build the LP64 Vulkan layer from Blood. The driver supplies every Vulkan
# entry point at runtime, so the build needs no Vulkan SDK or renderer tree.
set -euo pipefail
cd "$(dirname "$0")"
if [[ $(uname -sm) != 'Linux x86_64' ]]; then
    echo 'The DevBench Vulkan layer requires Linux x86-64.' >&2
    exit 1
fi
mkdir -p build
exec 8>>build/layer.lock
flock -x 8
work=$(mktemp -d build/telemetry.XXXXXXXX)
trap 'rm -rf -- "$work"' EXIT
blood build telemetry --release --emit staticlib --rt-prefix db_runtime -o "$work/telemetry.a"
# A driver thread can outlive a Vulkan instance. Keep the embedded runtime's
# pthread exit callbacks mapped until process exit. Only negotiation is public.
# Link compiler atomic helpers privately so Proton needs no extra DSO.
cc -shared -pthread -Wl,-z,defs,-z,relro,-z,now,-z,nodelete,-T,registry.ld \
    -Wl,--version-script=layer.map -Wl,--whole-archive "$work/telemetry.a" \
    -Wl,--no-whole-archive,-Bstatic -latomic -Wl,-Bdynamic -o "$work/devbench_prof.so"
mv -f -- "$work/devbench_prof.so" devbench_prof.so
