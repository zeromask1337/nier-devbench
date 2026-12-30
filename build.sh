#!/usr/bin/env bash
# Build all NieR DevBench native artifacts (companion DLL, Vulkan profiler layer and CLI).
set -euo pipefail
base=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
guest=0
cli_only=0
if (( $# == 0 )); then
    if [[ $OSTYPE == darwin* ]]; then cli_only=1; fi
elif (( $# == 1 )) && [[ $1 == --cli-only ]]; then
    cli_only=1
elif (( $# == 2 )) && [[ $1 == --target && $2 == linux-arm64 ]]; then
    guest=1
else
    echo "Usage: $0 [--cli-only | --target linux-arm64]" >&2
    exit 2
fi
# Serialize builders before taking a shared lock. A second builder waiting
# on this checkout must not prevent the first from upgrading its lock.
# shellcheck source=tools/build-cache.sh
source "$base/tools/build-cache.sh"
mkdir -p "$base/build"
exec 7>>"$base/build/cli.lock"
lock_fd -x 7
devbench_lock_build
cd "$base"
cli=bin/devbench
stamp=build/cli.key
if (( guest )); then
    stage=build/linux-arm64
    cli=$stage/bin/devbench
    stamp=build/linux-arm64-cli.key
fi
artifacts=("$base/$cli")
if (( !cli_only )); then
    "$base/companion/build.sh"
    if (( guest )); then
        export BLOOD_CPU=generic
        "$base/layers/build.sh" --target linux-arm64
    else
        "$base/layers/build.sh"
        artifacts+=("$base/companion/build/xinput1_4.dll" "$base/layers/devbench_prof."{so,json})
    fi
fi

# The CLI depends on the locked Blood packages. Include the actual sources
# from the package store, and defer to Blood for other dependency layouts.
cli_sources() {
    local store hash hashes
    [[ -f package.blood && -f package.lock && -z ${BLOOD_PKG_CACHE:-} ]] || return 1
    sha256sum build.sh tools/build-cache.sh || return 1
    if (( guest )); then sha256sum tools/linux-arm64/clang || return 1; fi
    blood_sources . ./companion/core ./layers || return 1
    store=${BLOOD_CACHE_DIR:-${XDG_CACHE_HOME:-$HOME/.cache}/blood}/v1/pkgs
    mapfile -t hashes < <(sed -nE 's/^[[:space:]]*hash: "blake3:([0-9a-f]{64})"$/\1/p' package.lock)
    [[ ${#hashes[@]} -gt 0 && ${#hashes[@]} == "$(grep -c 'LockedDep {' package.lock)" ]] || return 1
    for hash in "${hashes[@]}"; do
        [[ -f $store/$hash/package.blood ]] || return 1
        blood_sources "$store/$hash" || return 1
    done
}

# The CLI is an executable. Include the system startup objects and libraries
# that Clang can link, in addition to the compiler's own dependencies.
cli_toolchain() {
    local search dir paths
    local -a libraries=()
    [[ -z ${LIBRARY_PATH:-}${COMPILER_PATH:-}${GCC_EXEC_PREFIX:-}${CCC_OVERRIDE_OPTIONS:-} ]] || return 1
    if (( guest )); then
        zig version || return 1
        blood_toolchain clang ld.lld zig
        return
    fi
    blood_toolchain clang ld || return 1
    if [[ $OSTYPE == darwin* ]]; then
        local sdk
        sdk=$(xcrun --show-sdk-path) || return 1
        darwin_files "$sdk/SDKSettings.json" "$sdk/usr/lib/libSystem.tbd"
        return
    fi
    search=$(LC_ALL=C clang --print-search-dirs) || return 1
    [[ $search == *'libraries: ='* ]] || return 1
    printf '%s\0' "$search"
    IFS=: read -ra paths <<< "${search##*libraries: =}"
    for dir in "${paths[@]}"; do
        [[ -d $dir ]] || continue
        libraries+=("$dir")
    done
    (( ${#libraries[@]} )) || return 1
    # Several search paths usually resolve to the same system directory.
    # Filter names before asking stat to follow the selected symlinks.
    # shellcheck disable=SC2185 # find receives its paths from -files0-from.
    realpath -ez -- "${libraries[@]}" | LC_ALL=C sort -zu |
        LC_ALL=C find -files0-from - -maxdepth 1 -regextype posix-extended \
            -regex '.*/([^/]*crt[^/]*\.o|lib(c|c_nonshared|dl|gcc|gcc_s|gcc_eh|m|mvec|pthread|rt)\.(a|so[^/]*))' -print0 |
        LC_ALL=C sort -z | xargs -0r stat -Lc '%n %i %s %y %z'
}

mkdir -p "${cli%/*}"
key=
# A forced compile needs no new CLI record. An old record remains usable
# only if the next build verifies both its inputs and the executable bytes.
if [[ ${DEVBENCH_FORCE_REBUILD:-} != 1 ]] &&
   sources=$(cli_sources | sha256sum) && toolchain=$(cli_toolchain | sha256sum); then
    key="$sources $toolchain"
fi
if [[ ! -x "$cli" ]] || ! cache_matches "$cli" "$stamp" "$key"; then
    work=$(mktemp -d "$base/${cli%/*}/.build.XXXXXXXX")
    trap 'rm -rf -- "$work"' EXIT
    if (( guest )); then
        BLOOD_CC="$base/tools/linux-arm64/clang" blood build --release --target linux-arm64 -o "$work/devbench"
        headers=$(llvm-readelf -hl "$work/devbench")
        if [[ $headers != *AArch64* || $headers != */lib/ld-linux-aarch64.so.1* || $headers != *GNU_RELRO* ]]; then
            echo 'Unexpected guest CLI architecture, interpreter or memory protections.' >&2
            exit 1
        fi
    else
        blood build --release -o "$work/devbench"
    fi
    if [[ -n $key ]]; then digest=$(sha256sum < "$work/devbench"); fi
    # Renderer children verify their DevBench ancestor by inode. Preserve that
    # identity on repeat builds and coordinate a changed binary with test-nvr,
    # build-nvr and sessions using their existing benchmark lock.
    if [[ ! -x "$cli" || -L "$cli" ]] || ! cmp -s -- "$work/devbench" "$cli"; then
        devbench_lock_publication
        mv -f -- "$work/devbench" "$cli"
    fi
    if [[ -n $key ]] && current=$(cli_sources | sha256sum) && [[ $sources == "$current" ]]; then
        echo "$key $digest" > "$work/cli.key"
        mv -f -- "$work/cli.key" "$stamp"
    fi
fi
if (( guest )); then
    # Keep the loader's relative library path and the CLI's project layout.
    # Publish complete files only after all three compilers have succeeded.
    mkdir -p "$stage"/{layers,companion/build,config}
    for path in layers/devbench_prof.{so,json} companion/build/xinput1_4.dll config/locations.json; do
        source=$path
        if [[ $path == layers/* ]]; then source=layers/build/linux-arm64/${path##*/}; fi
        if [[ -L $stage/$path ]] || ! cmp -s "$source" "$stage/$path"; then
            devbench_lock_publication
            cp "$source" "$stage/$path.tmp"
            mv -f "$stage/$path.tmp" "$stage/$path"
        fi
        artifacts+=("$base/$stage/$path")
    done
fi
echo "NieR DevBench build complete:"
ls -lh "${artifacts[@]}"
