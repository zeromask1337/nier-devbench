#!/usr/bin/env bash
# Shared by the three release builds. Callers use pipefail and treat an
# incomplete fingerprint as a cache miss. Never source a cache record.

# Re-enter the calling script before it uses mapfile or exports test functions.
if (( BASH_VERSINFO[0] < 4 )); then
    for shell in /opt/homebrew/bin/bash /usr/local/bin/bash; do
        if [[ -x $shell && ! $shell -ef $BASH ]]; then exec "$shell" "$0" "$@"; fi
    done
    echo 'DevBench builds require Bash 4+ (brew install bash).' >&2
    exit 1
fi
# A nested build under blood test inherits the launcher's recursion guard.
# Reset it for our new invocation or the PATH compiler ignores the pin.
unset BLOOD_TOOLCHAIN_ACTIVE
export BLOOD_TOOLCHAIN=0.0.24
if [[ $OSTYPE == darwin* ]]; then
    # Prefer Homebrew LLVM to Apple's clang while respecting caller overrides.
    for prefix in /opt/homebrew /usr/local; do
        for formula in llvm@22 llvm lld@22 lld; do
            dir=$prefix/opt/$formula/bin
            if [[ -d $dir && :$PATH: != *":$dir:"* ]]; then
                case ":$PATH:" in
                    *:/usr/bin:*)
                        path=:$PATH:
                        path=${path/:\/usr\/bin:/:$dir:\/usr\/bin:}
                        PATH=${path:1:-1} ;;
                    *) PATH="$PATH:$dir" ;;
                esac
            fi
        done
    done
    export PATH
fi

if ! command -v sha256sum >/dev/null; then
    # shellcheck disable=SC2120 # Build scripts hash files as well as stdin.
    sha256sum() { shasum -a 256 "$@"; }
fi

# Lock an inherited open file description, so the shell retains the lock
# after the helper exits. Tests also use the blocking and unlock operations.
lock_fd() {
    if command -v flock >/dev/null; then
        flock "$@"
    else
        python3 - "$@" <<'PY'
import fcntl, sys
flags = {"-x": fcntl.LOCK_EX, "-s": fcntl.LOCK_SH, "-n": fcntl.LOCK_NB, "-u": fcntl.LOCK_UN}
try:
    fcntl.flock(int(sys.argv[-1]), sum(flags[arg] for arg in sys.argv[1:-1]))
except BlockingIOError:
    sys.exit(1)
PY
    fi
}

canonical_file() {
    if [[ $OSTYPE == darwin* ]]; then
        python3 -c 'import pathlib, sys; print(pathlib.Path(sys.argv[1]).resolve(strict=True))' "$1"
    else
        realpath -e "$1"
    fi
}

# BSD stat lacks sub-second timestamps. Include the file identity and both
# nanosecond timestamps, also for the compiler store and SDK dependencies.
darwin_files() {
    python3 - "$@" <<'PY'
import os, sys
def stamp(path):
    st = os.stat(path)
    print(repr(path), st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns)
def fail(error):
    raise error
for path in sys.argv[1:]:
    stamp(path)
    if os.path.isdir(path):
        for root, dirs, files in os.walk(path, onerror=fail, followlinks=True):
            dirs.sort()
            for name in sorted(files):
                stamp(os.path.join(root, name))
PY
}

# Hold the renderer's shared build lock before any compiler runs. The
# top-level build upgrades this same descriptor to publish a changed CLI.
devbench_lock_build() {
    local runtime=${XDG_RUNTIME_DIR:-/run/user/$UID}
    local lock=${NVR_BENCH_LOCK:-$runtime/nvr-benchmark.lock}
    # Offline build hosts without a login session have no local runner.
    devbench_lock_held=0
    if [[ -z ${NVR_BENCH_LOCK:-} && -z ${XDG_RUNTIME_DIR:-} && ! -d $runtime ]]; then
        return 0
    fi
    exec 9>>"$lock"
    if ! lock_fd -s -n 9; then
        printf 'Cannot acquire %s. Retry after the benchmark finishes.\n' "$lock" >&2
        return 1
    fi
    devbench_lock_held=1
}

devbench_lock_publication() {
    if (( devbench_lock_held )) && ! lock_fd -x -n 9; then
        echo "DevBench is busy. Rebuild when renderer work has finished." >&2
        return 1
    fi
}

# Hash paths as well as contents. Blood discovers files outside src and
# rejects symlinks. Let Blood handle non-regular inputs and unreadable trees.
blood_sources() (
    cd "$1" || return 1
    shift
    local child other
    local hash=(sha256sum)
    if ! type -P sha256sum >/dev/null; then hash=(shasum -a 256); fi
    local skip=(-path ./.git)
    for child in "$@"; do
        # A nested package owns its sources only while its manifest exists.
        [[ -f $child/package.blood && ! -L $child ]] || continue
        skip+=(-o -path "$child")
    done
    other=$(find . \( "${skip[@]}" \) -prune -o ! -type f ! -type d -print -quit) || return 1
    [[ -z $other ]] || return 1
    find . \( "${skip[@]}" \) -prune -o -type f \( -name '*.blood' -o -name package.lock \) -print0 |
        LC_ALL=C sort -z | xargs -0r "${hash[@]}"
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
    if [[ $OSTYPE == darwin* ]]; then
        local libs lib
        libs=$(otool -L "${paths[@]}" | awk '/^\t\// {print $1}' | LC_ALL=C sort -u) || return 1
        while IFS= read -r lib; do
            # System libraries may live only in the dyld shared cache.
            if [[ -f $lib ]]; then paths+=("$lib"); fi
        done <<< "$libs"
        darwin_files "${paths[@]}"
        return
    fi
    stat -Lc '%n %i %s %y %z' -- "${paths[@]}" || return 1
    tool_libraries "${paths[@]}" | awk '$2 == "=>" && $3 ~ /^\// {print $3}' |
        LC_ALL=C sort -u | xargs -r -d '\n' stat -Lc '%n %i %s %y %z'
}

blood_toolchain() {
    local name compiler version installed launcher
    version=$(blood --version) || return 1
    printf '%s\n' "$version"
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
    if [[ $OSTYPE == darwin* ]]; then
        uname -smr || return 1
        sysctl -n machdep.cpu.brand_string || return 1
        printf '%s\0' "${SDKROOT:-}" "${MACOSX_DEPLOYMENT_TARGET:-}" "${DEVELOPER_DIR:-}" "${DYLD_LIBRARY_PATH:-}"
    else
        grep -m1 '^flags[[:space:]]*:' /proc/cpuinfo || return 1
    fi
    compiler=$(canonical_file "$(type -P blood)") || return 1
    # A package pin can make the PATH executable launch a different compiler.
    # Track both binaries and the selected compiler's standard library.
    [[ $version =~ ^blood\ ([0-9]+\.[0-9]+\.[0-9]+)\  ]] || return 1
    installed="$HOME/.blood/toolchains/v${BASH_REMATCH[1]}/blood"
    if [[ ! $installed -ef $compiler ]]; then
        launcher=$(BLOOD_TOOLCHAIN=local blood --version) || return 1
        if [[ $launcher != "$version" ]]; then
            compiler=$(canonical_file "$installed") || return 1
            set -- "$compiler" "$@"
        fi
    fi
    if [[ -d ${compiler%/*}/std-store ]]; then
        if [[ $OSTYPE == darwin* ]]; then
            darwin_files "${compiler%/*}/std-store" || return 1
        else
            find -L "${compiler%/*}/std-store" -type f -printf '%p %i %s %T@ %C@\n' | LC_ALL=C sort || return 1
        fi
    fi
    compiler_tools blood "$@"
}

# Previously published artifacts are verified on every cache hit.
cache_matches() {
    local file=$1 stamp=$2 key=$3 digest
    [[ ${DEVBENCH_FORCE_REBUILD:-} != 1 && -n $key && -s $file && -f $file && ! -L $file &&
       -f $stamp && ! -L $stamp ]] || return 1
    # shellcheck disable=SC2119 # Always read the digest input from stdin.
    digest=$(sha256sum < "$file") || return 1
    [[ $(<"$stamp") == "$key $digest" ]]
}
