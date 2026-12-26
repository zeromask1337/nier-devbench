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

# Ask the loader directly to avoid ldd's extra processes per compiler tool.
tool_libraries() {
    local loader tool
    if loader=$(type -P ld.so); then
        for tool in "$@"; do
            "$loader" --list "$tool" || return 1
        done
    else
        LC_ALL=C ldd "$@"
    fi
}

layer_sources() {
    # Blood discovers sources throughout the package and rejects symlinks.
    # Defer to the compiler if the tree contains non-regular inputs.
    [[ -z $(find . ! -type f ! -type d -print -quit) ]] || return 1
    sha256sum build.sh || return 1
    find . -type f \( -name '*.blood' -o -name package.lock \) -print0 |
        LC_ALL=C sort -z | xargs -0r sha256sum
}

layer_toolchain() {
    blood --version || return 1
    printf '%s\0' "${CCC_OVERRIDE_OPTIONS:-}" "${LD_PRELOAD:-}"
    local name
    for name in "${!BLOOD_@}"; do
        # Worker count only changes scheduling. Custom toolchains, profiles
        # or standard libraries may change in place outside this package.
        case "$name" in
            BLOOD_JOBS) continue ;;
            BLOOD_AR|BLOOD_CC|BLOOD_LD|BLOOD_LLVM_BIN|BLOOD_LIBLLVM|BLOOD_PGO_*|BLOOD_STD_*|BLOOD_SYSROOT) return 1 ;;
        esac
        printf '%s=%s\0' "$name" "${!name}"
    done
    # The archive can target the host CPU. Include its instruction set.
    grep -m1 '^flags[[:space:]]*:' /proc/cpuinfo || return 1
    local tools=(blood ld llvm-ar llvm-objcopy llvm-link opt clang) paths compiler
    mapfile -t paths < <(type -P "${tools[@]}")
    (( ${#paths[@]} == ${#tools[@]} )) || return 1
    compiler=$(realpath -e "${paths[0]}") || return 1
    if [[ -d ${compiler%/*}/std-store ]]; then
        find -L "${compiler%/*}/std-store" -type f -printf '%p %i %s %T@ %C@\n' | LC_ALL=C sort || return 1
    fi
    stat -Lc '%n %i %s %y %z' -- "${paths[@]}" || return 1
    tool_libraries "${paths[@]}" | awk '$2 == "=>" && $3 ~ /^\// {print $3}' |
        LC_ALL=C sort -u | xargs -r -d '\n' stat -Lc '%n %i %s %y %z'
}

cached() {
    local file=$1 stamp=${1%.*}.key
    [[ -n $key && -s $file && -f $stamp && $(<"$stamp") == "$key $(sha256sum < "$file")" ]]
}

# Blood still prelinks and archives a fully cached build. Cache its output
# separately from the optimized lookup. An incomplete fingerprint disables
# reuse. The symbol check and final system link always run.
key=
if sources=$(layer_sources | sha256sum) && toolchain=$(layer_toolchain | sha256sum); then
    key="$sources $toolchain"
fi
archive=build/profiler.a
if ! cached "$archive"; then
    archive="$work/profiler.a"
    blood build telemetry --release --emit staticlib --rt-prefix db_runtime -o "$archive"
fi

# Blood 0.0.23 leaves both compiler atomics as calls through libatomic.
# Optimize just the allocation-free idle lookup.
idle=build/idle.o
if ! cached "$idle"; then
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
if [[ -n $key && ( $archive == "$work/"* || $idle == "$work/"* ) ]] &&
   current=$(layer_sources | sha256sum) && [[ $sources == "$current" ]]; then
    for file in "$archive" "$idle"; do
        [[ $file == "$work/"* ]] || continue
        stamp=${file%.*}.key
        echo "$key $(sha256sum < "$file")" > "$stamp"
        mv -f -- "$file" "$stamp" build/
    done
fi
mv -f -- "$work/devbench_prof.so" devbench_prof.so
