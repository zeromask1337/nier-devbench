#!/usr/bin/env bash
# Build the LP64 Vulkan layer from Blood. The driver supplies every Vulkan
# entry point at runtime, so the build needs no Vulkan SDK or renderer tree.
set -euo pipefail
base=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
# shellcheck source=tools/build-cache.sh
source "$base/../tools/build-cache.sh"
devbench_lock_build
cd "$base"
if [[ $(uname -sm) != 'Linux x86_64' ]]; then
    echo 'The DevBench Vulkan layer requires Linux x86-64.' >&2
    exit 1
fi
mkdir -p build
exec 8>>build/layer.lock
flock -x 8
work=$(mktemp -d build/telemetry.XXXXXXXX)
trap 'rm -rf -- "$work"' EXIT

layer_sources() {
    sha256sum build.sh ../tools/build-cache.sh || return 1
    blood_sources .
}

# Blood still prelinks and archives a fully cached build. Cache its output
# separately from the optimized lookup. An incomplete fingerprint disables
# reuse. The symbol check and final system link always run.
key=
if [[ ${DEVBENCH_FORCE_REBUILD:-} != 1 ]] &&
   sources=$(layer_sources | sha256sum) &&
   toolchain=$(blood_toolchain ld llvm-ar llvm-objcopy llvm-link opt clang | sha256sum); then
    key="$sources $toolchain"
fi
archive=build/profiler.a
if ! cache_matches "$archive" build/profiler.key "$key"; then
    archive="$work/profiler.a"
    blood build telemetry --release --emit staticlib --rt-prefix db_runtime -o "$archive"
fi

# Blood 0.0.23 leaves both compiler atomics as calls through libatomic.
# Optimize just the allocation-free idle lookup.
idle=build/idle.o
if ! cache_matches "$idle" build/idle.key "$key"; then
    idle="$work/idle.o"
    BLOOD_CPU=generic blood build telemetry.main --release --emit ir -o "$work/ir"
    # Blood emits the lookup and its inline helpers together. Find the
    # definition by name, so LLVM needn't parse the rest of the program.
    # The import check below rejects any new cross-shard dependencies.
    if ! shard=$(LC_ALL=C grep -l '^define .*@db_idle_ir(' "$work"/ir/*.ll) ||
       [[ $shard == *$'\n'* ]]; then
        echo 'Expected exactly one Blood IR shard defining db_idle_ir.' >&2
        exit 1
    fi
    llvm-link "$shard" |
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
    -Wl,--version-script=layer.map -Wl,--whole-archive "$archive" \
    -Wl,--no-whole-archive "$idle" -Wl,-Bstatic -latomic -Wl,-Bdynamic -o "$work/devbench_prof.so"
# Only cache a successful build whose sources stayed unchanged during compilation.
if [[ ${DEVBENCH_FORCE_REBUILD:-} == 1 ]]; then
    # Keep both fresh outputs available to ABI clients. The next normal
    # build must match the old records, including the new files' digests.
    mv -f -- "$archive" "$idle" build/
elif [[ -n $key && ( $archive == "$work/"* || $idle == "$work/"* ) ]] &&
   current=$(layer_sources | sha256sum) && [[ $sources == "$current" ]]; then
    for file in "$archive" "$idle"; do
        [[ $file == "$work/"* ]] || continue
        stamp=${file%.*}.key
        echo "$key $(sha256sum < "$file")" > "$stamp"
        mv -f -- "$file" "$stamp" build/
    done
fi
mv -f -- "$work/devbench_prof.so" devbench_prof.so
