#!/usr/bin/env bash
# Build the LP64 Vulkan layer from Blood. The driver supplies every Vulkan
# entry point at runtime, so the build needs no Vulkan SDK or renderer tree.
set -euo pipefail
base=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
# shellcheck source=tools/build-cache.sh
source "$base/../tools/build-cache.sh"
devbench_lock_build
cd "$base"
target=linux-x64
if [[ $OSTYPE == darwin* ]]; then target=linux-arm64; fi
if (( $# == 2 )) && [[ $1 == --target ]]; then
    target=$2
elif (( $# )); then
    echo "Usage: $0 [--target linux-x64|linux-arm64]" >&2
    exit 2
fi
cache=build
out=.
blood_args=()
clang_args=()
linker=(cc)
case "$target" in
    linux-x64)
        if [[ $(uname -sm) != 'Linux x86_64' ]]; then
            echo 'The linux-x64 layer requires a Linux x86-64 build host.' >&2
            exit 1
        fi ;;
    linux-arm64)
        cache=build/linux-arm64
        out=$cache
        export BLOOD_CPU=generic
        blood_args=(--target linux-arm64)
        # Keep the lookup independent of outlined atomic runtime helpers.
        clang_args=(--target=aarch64-linux-gnu -mno-outline-atomics)
        linker=(zig cc -target aarch64-linux-gnu -s) ;;
    *) echo "Unsupported layer target: $target" >&2; exit 2 ;;
esac
mkdir -p "$cache"
exec 8>>build/layer.lock
lock_fd -x 8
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
    key="$target $sources $toolchain"
fi
archive=$cache/profiler.a
if ! cache_matches "$archive" "$cache/profiler.key" "$key"; then
    archive="$work/profiler.a"
    blood build telemetry --release "${blood_args[@]}" --emit staticlib --rt-prefix db_runtime -o "$archive"
fi

# Blood 0.0.24 leaves both compiler atomics as calls through libatomic.
# Optimize just the allocation-free idle lookup.
idle=$cache/idle.o
if ! cache_matches "$idle" "$cache/idle.key" "$key"; then
    idle="$work/idle.o"
    BLOOD_CPU=generic blood build telemetry.main --release "${blood_args[@]}" --emit ir -o "$work/ir"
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
        s/^  (%[[:alnum:]_]+) = call i64 @__atomic_load_8\(i64 (%[[:alnum:]_]+), i32 2\)$/  \1.addr = inttoptr i64 \2 to ptr\
  \1 = load atomic i64, ptr \1.addr acquire, align 8/
        s/^  (%[[:alnum:]_]+) = call i32 @__atomic_fetch_add_4\(i64 (%[[:alnum:]_]+), i32 1, i32 0\)$/  \1.addr = inttoptr i64 \2 to ptr\
  \1 = atomicrmw add ptr \1.addr, i32 1 monotonic, align 4/
    ' "$work/idle.ll" > "$work/native.ll"
    if ! grep -q '^define hidden i64 @db_idle_target(i64 %p0, i32 %p1, i64 %p2)' "$work/native.ll" ||
       [[ $(grep -c ' = load atomic i64, ' "$work/native.ll") != 1 ]] ||
       [[ $(grep -c ' = atomicrmw add ' "$work/native.ll") != 1 ]] ||
       grep -q 'call .*@__atomic_' "$work/native.ll"; then
        echo 'Unexpected Blood idle lookup IR. Review the compiler atomics before linking.' >&2
        exit 1
    fi
    clang --no-default-config "${clang_args[@]}" -c -O3 -fPIC -Wno-override-module "$work/native.ll" -o "$idle"
fi
if [[ $(llvm-nm --undefined-only --format=just-symbols "$idle") != db_registry ]]; then
    echo 'The idle lookup must depend only on the private registry.' >&2
    exit 1
fi

# A driver thread can outlive a Vulkan instance. Keep the embedded runtime's
# pthread exit callbacks mapped until process exit. Only negotiation is public.
# Link compiler atomic helpers privately so Proton needs no extra DSO.
"${linker[@]}" -shared -pthread -Wl,-z,defs,-z,relro,-z,now,-z,nodelete,-T,registry.ld \
    -Wl,--version-script=layer.map -Wl,--whole-archive "$archive" \
    -Wl,--no-whole-archive "$idle" -Wl,-Bstatic -latomic -Wl,-Bdynamic -o "$work/devbench_prof.so"
if [[ $target == linux-arm64 ]]; then
    so=$work/devbench_prof.so
    symbols=$(llvm-nm --dynamic --defined-only --format=just-symbols "$so")
    dynamic=$(llvm-readelf -d "$so")
    headers=$(llvm-readelf -hl "$so")
    if [[ $headers != *AArch64* || $headers != *GNU_RELRO* || $symbols != vkNegotiateLoaderLayerInterfaceVersion ||
          $dynamic != *NOW* || $dynamic != *NODELETE* || $dynamic == *libatomic* ]]; then
        echo 'Unexpected layer exports, binding flags or atomic dependencies.' >&2
        exit 1
    fi
    cp devbench_prof.json "$work/"
    mv -f "$work/devbench_prof.json" "$out/"
fi
# Only cache a successful build whose sources stayed unchanged during compilation.
if [[ ${DEVBENCH_FORCE_REBUILD:-} == 1 ]]; then
    # Keep both fresh outputs available to ABI clients. The next normal
    # build must match the old records, including the new files' digests.
    mv -f -- "$archive" "$idle" "$cache/"
elif [[ -n $key && ( $archive == "$work/"* || $idle == "$work/"* ) ]] &&
   current=$(layer_sources | sha256sum) && [[ $sources == "$current" ]]; then
    for file in "$archive" "$idle"; do
        [[ $file == "$work/"* ]] || continue
        stamp=${file%.*}.key
        echo "$key $(sha256sum < "$file")" > "$stamp"
        mv -f -- "$file" "$stamp" "$cache/"
    done
fi
mv -f -- "$work/devbench_prof.so" "$out/devbench_prof.so"
printf '%s/devbench_prof.so\n' "$(cd "$out" && pwd -P)"
