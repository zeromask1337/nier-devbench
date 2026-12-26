#!/usr/bin/env bash
# Shared by the three release builds. Callers use pipefail and treat an
# incomplete fingerprint as a cache miss. Never source a cache record.

# Hash paths as well as contents. Blood discovers files outside src and
# rejects symlinks. Let Blood handle non-regular inputs and unreadable trees.
blood_sources() (
    cd "$1" || return 1
    shift
    local child other
    local skip=(-path ./.git)
    for child in "$@"; do
        # A nested package owns its sources only while its manifest exists.
        [[ -f $child/package.blood && ! -L $child ]] || continue
        skip+=(-o -path "$child")
    done
    other=$(find . \( "${skip[@]}" \) -prune -o ! -type f ! -type d -print -quit) || return 1
    [[ -z $other ]] || return 1
    find . \( "${skip[@]}" \) -prune -o -type f \( -name '*.blood' -o -name package.lock \) -print0 |
        LC_ALL=C sort -z | xargs -0r sha256sum
)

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

compiler_tools() {
    local paths
    mapfile -t paths < <(type -P "$@")
    (( ${#paths[@]} == $# )) || return 1
    stat -Lc '%n %i %s %y %z' -- "${paths[@]}" || return 1
    tool_libraries "${paths[@]}" | awk '$2 == "=>" && $3 ~ /^\// {print $3}' |
        LC_ALL=C sort -u | xargs -r -d '\n' stat -Lc '%n %i %s %y %z'
}

blood_toolchain() {
    local name compiler
    blood --version || return 1
    printf '%s\0' "${CCC_OVERRIDE_OPTIONS:-}" "${LD_PRELOAD:-}"
    for name in "${!BLOOD_@}"; do
        # Worker count only changes scheduling. External toolchains and
        # profile data can change in place without an environment change.
        case "$name" in
            BLOOD_JOBS) continue ;;
            BLOOD_AR|BLOOD_CC|BLOOD_LD|BLOOD_LLVM_*|BLOOD_LIBLLVM|BLOOD_PGO_*|BLOOD_STD_*|BLOOD_SYSROOT) return 1 ;;
        esac
        printf '%s=%s\0' "$name" "${!name}"
    done
    grep -m1 '^flags[[:space:]]*:' /proc/cpuinfo || return 1
    compiler=$(realpath -e "$(type -P blood)") || return 1
    if [[ -d ${compiler%/*}/std-store ]]; then
        find -L "${compiler%/*}/std-store" -type f -printf '%p %i %s %T@ %C@\n' | LC_ALL=C sort || return 1
    fi
    compiler_tools blood "$@"
}

# Previously published artifacts are verified on every cache hit.
cache_matches() {
    local file=$1 stamp=$2 key=$3 digest
    [[ ${DEVBENCH_FORCE_REBUILD:-} != 1 && -n $key && -s $file && -f $file && ! -L $file &&
       -f $stamp && ! -L $stamp ]] || return 1
    digest=$(sha256sum < "$file") || return 1
    [[ $(<"$stamp") == "$key $digest" ]]
}
