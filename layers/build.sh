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

# Blood 0.0.23 leaves both compiler atomics as calls through libatomic.
# Optimize just the allocation-free idle lookup across Blood's IR shards.
# Keep the library runtime, guarded entry points and other atomics intact.
# The isolated IR build is more expensive than the cached library build.
# Include all package sources, including code reachable only from main.
idle_inputs() {
    sha256sum build.sh package.blood src/*.blood || return 1
    blood --version || return 1
    printf '%s\0' "${BLOOD_LIBLLVM:-}" "${CCC_OVERRIDE_OPTIONS:-}" "${LD_PRELOAD:-}"
    local tool path
    for tool in blood llvm-link opt clang; do
        path=$(command -v "$tool") || return 1
        stat -Lc '%n %i %s %y %z' "$path" || return 1
        ldd "$path" | awk '$2 == "=>" && $3 ~ /^\// {print $3}' |
            LC_ALL=C sort -u | xargs -r -d '\n' stat -Lc '%n %i %s %y %z' || return 1
    done
}

key=
if ! key=$(idle_inputs | sha256sum); then key=; fi
if [[ -n $key && -s build/idle.o && -f build/idle.key &&
      $(<build/idle.key) == "$key $(sha256sum < build/idle.o)" ]]; then
    idle=build/idle.o
else
    idle="$work/idle.o"
    BLOOD_CPU=generic blood build telemetry.main --release --emit ir -o "$work/ir"
    llvm-link "$work"/ir/*-shard_*.ll "$work"/ir/*-const_shard_*.ll "$work"/ir/*-entry.ll |
        opt -passes='internalize,globaldce' --internalize-public-api-list=db_idle_ir -S -o "$work/idle.ll"
    # Match only a 64-bit acquire load (2) and a relaxed (0) 32-bit increment.
    # Use a separate link name so the static library cannot bind the unoptimized
    # callback locally. Refuse changes to the ABI, memory orders or dependencies.
    sed -E '
        s/@db_idle_ir\(/@db_idle_target(/
        s/^  (%\w+) = call i64 @__atomic_load_8\(i64 (%\w+), i32 2\)$/  \1.addr = inttoptr i64 \2 to ptr\n  \1 = load atomic i64, ptr \1.addr acquire, align 8/
        s/^  (%\w+) = call i32 @__atomic_fetch_add_4\(i64 (%\w+), i32 1, i32 0\)$/  \1.addr = inttoptr i64 \2 to ptr\n  \1 = atomicrmw add ptr \1.addr, i32 1 monotonic, align 4/
    ' "$work/idle.ll" > "$work/native.ll"
    if ! grep -q '^define hidden i64 @db_idle_target(i64 %p0, i32 %p1, i64 %p2)' "$work/native.ll" ||
       [[ $(grep -c ' = load atomic i64, ' "$work/native.ll") != 1 ]] ||
       [[ $(grep -c ' = atomicrmw add ' "$work/native.ll") != 1 ]] ||
       grep -q 'call .*@__atomic_' "$work/native.ll"; then
        echo 'Unexpected Blood idle lookup IR. Review the compiler atomics before linking.' >&2
        exit 1
    fi
    clang --no-default-config -c -O3 -fPIC -Wno-override-module "$work/native.ll" -o "$idle"
fi
if [[ $(llvm-nm --undefined-only --format=just-symbols "$idle") != db_registry ]]; then
    echo 'The idle lookup must depend only on the private registry.' >&2
    exit 1
fi

# A driver thread can outlive a Vulkan instance. Keep the embedded runtime's
# pthread exit callbacks mapped until process exit. Only negotiation is public.
# Link compiler atomic helpers privately so Proton needs no extra DSO.
cc -shared -pthread -Wl,-z,defs,-z,relro,-z,now,-z,nodelete,-T,registry.ld \
    -Wl,--version-script=layer.map -Wl,--whole-archive "$work/telemetry.a" \
    -Wl,--no-whole-archive "$idle" -Wl,-Bstatic -latomic -Wl,-Bdynamic -o "$work/devbench_prof.so"
if [[ -n $key && $idle != build/idle.o ]]; then
    echo "$key $(sha256sum < "$idle")" > "$work/idle.key"
    mv -f -- "$idle" build/idle.o
    mv -f -- "$work/idle.key" build/idle.key
fi
mv -f -- "$work/devbench_prof.so" devbench_prof.so
