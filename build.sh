#!/usr/bin/env bash
# Build all NieR DevBench native artifacts (companion DLL, Vulkan profiler layer and CLI).
set -euo pipefail
base=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
if (( $# > 1 )) || [[ $# == 1 && $1 != --cli-only ]]; then
    echo "Usage: $0 [--cli-only]" >&2
    exit 2
fi
# Serialize builders before taking a shared lock. A second builder waiting
# on this checkout must not prevent the first from upgrading its lock.
# shellcheck source=tools/build-cache.sh
source "$base/tools/build-cache.sh"
mkdir -p "$base/build"
exec 7>>"$base/build/cli.lock"
flock -x 7
devbench_lock_build
artifacts=("$base/bin/devbench")
if (( $# == 0 )); then
    "$base/companion/build.sh"
    "$base/layers/build.sh"
    artifacts+=("$base/companion/build/xinput1_4.dll" "$base/layers/devbench_prof.so" "$base/layers/devbench_prof.json")
fi
cd "$base"

# The CLI depends on the locked Blood packages. Include the actual sources
# from the package store, and defer to Blood for other dependency layouts.
cli_sources() {
    local store hash hashes
    [[ -f package.blood && -f package.lock && -z ${BLOOD_PKG_CACHE:-} ]] || return 1
    sha256sum build.sh tools/build-cache.sh || return 1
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
    blood_toolchain clang ld || return 1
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

mkdir -p bin
key=
# A forced compile needs no new CLI record. An old record remains usable
# only if the next build verifies both its inputs and the executable bytes.
if [[ ${DEVBENCH_FORCE_REBUILD:-} != 1 ]] &&
   sources=$(cli_sources | sha256sum) && toolchain=$(cli_toolchain | sha256sum); then
    key="$sources $toolchain"
fi
if [[ ! -x bin/devbench ]] || ! cache_matches bin/devbench build/cli.key "$key"; then
    work=$(mktemp -d "$base/bin/.build.XXXXXXXX")
    trap 'rm -rf -- "$work"' EXIT
    blood build --release -o "$work/devbench"
    if [[ -n $key ]]; then digest=$(sha256sum < "$work/devbench"); fi
    # Renderer children verify their DevBench ancestor by inode. Preserve that
    # identity on repeat builds and coordinate a changed binary with test-nvr,
    # build-nvr and sessions using their existing benchmark lock.
    if [[ ! -x bin/devbench || -L bin/devbench ]] || ! cmp -s -- "$work/devbench" bin/devbench; then
        devbench_lock_publication
        mv -f -- "$work/devbench" bin/devbench
    fi
    if [[ -n $key ]] && current=$(cli_sources | sha256sum) && [[ $sources == "$current" ]]; then
        echo "$key $digest" > "$work/cli.key"
        mv -f -- "$work/cli.key" build/cli.key
    fi
fi
echo "NieR DevBench build complete:"
ls -lh "${artifacts[@]}"
