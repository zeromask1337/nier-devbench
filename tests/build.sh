#!/usr/bin/env bash
# Offline regression checks for CLI reuse and publication.
set -euo pipefail
base=$(cd "$(dirname "$0")/.." && pwd -P)
# shellcheck source=tools/build-cache.sh
source "$base/tools/build-cache.sh"
inode_of() {
    if [[ $OSTYPE == darwin* ]]; then stat -f %i "$1"; else stat -c %i "$1"; fi
}
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
mkdir "$temp/work"
cd "$temp/work"

# Use the actual toolchain identities, with a cheap, observable stand-in for
# compiler output. Keep the locked package outside the project source tree.
mkdir -p bin layers companion/build tools
cp "$base/tools/build-cache.sh" tools/
cp "$base"/{build.sh,package.blood,package.lock} .
cp /usr/bin/true layers/build.sh
cp /usr/bin/true companion/build.sh
touch companion/build/xinput1_4.dll layers/devbench_prof.{so,json}
export BLOOD_CACHE_DIR="$temp/store" NVR_BENCH_LOCK="$temp/test.lock" TEST_CLI=/usr/bin/true
dep="$BLOOD_CACHE_DIR/v1/pkgs/$(sed -n 's/.*blake3:\([0-9a-f]*\)"/\1/p' package.lock)"
mkdir -p "$dep"
touch "$dep/package.blood"
# shellcheck disable=SC2329 # The child build calls the compiler.
blood() {
    if [[ $1 != build ]]; then command blood "$@"; return; fi
    [[ $2 == --release && $3 == -o ]] || return 1
    echo build >> calls
    cp "$TEST_CLI" "$4"
}
export -f blood

shared_build() (
    exec 6>>"$NVR_BENCH_LOCK"
    lock_fd -s 6
    ./build.sh
)

./build.sh >/dev/null
inode=$(inode_of bin/devbench)
# Reuse under the benchmark lock, including after a worker-count change.
BLOOD_JOBS=1 shared_build >/dev/null
[[ $(<calls) == build ]]
DEVBENCH_FORCE_REBUILD=1 shared_build >/dev/null
./build.sh >/dev/null
[[ $(wc -l < calls) -eq 2 && $(inode_of bin/devbench) == "$inode" ]]

# A different executable cannot be published while a benchmark is active.
# A failed replacement must not certify the old bytes for the new inputs.
export TEST_CLI=/usr/bin/false
touch extra.blood
if shared_build >blocked.log 2>&1; then exit 1; fi
grep -q 'DevBench is busy' blocked.log
cmp bin/devbench /usr/bin/true
./build.sh >/dev/null
cmp bin/devbench /usr/bin/false

# Locked dependency changes, corrupted outputs and missing execute permission.
export TEST_CLI=/usr/bin/true
echo changed >> "$dep/package.blood"
./build.sh >/dev/null
cmp bin/devbench /usr/bin/true
cp /usr/bin/false bin/devbench
./build.sh >/dev/null
cmp bin/devbench /usr/bin/true
chmod -x bin/devbench
./build.sh >/dev/null
[[ -x bin/devbench ]]

# Losing an input must bypass the shortcut. Serialize competing builders.
rm "$dep/package.blood"
export TEST_CLI=/usr/bin/false
./build.sh >/dev/null
cmp bin/devbench /usr/bin/false
touch "$dep/package.blood"
rm calls
./build.sh >/dev/null &
other=$!
./build.sh >/dev/null
wait "$other"
[[ $(<calls) == build ]]

# Simulate a PATH launcher selecting the pinned toolchain. A replaced
# compiler or standard library must invalidate reuse even at the same version.
(
    export HOME="$temp/home"
    selected="$HOME/.blood/toolchains/v1.2.3"
    mkdir -p "$selected/std-store"
    cp /usr/bin/true "$selected/blood"
    # shellcheck disable=SC2329 # The child build calls the compiler.
    blood() {
        case "$1" in
            --version)
                if [[ ${BLOOD_TOOLCHAIN:-} == local ]]; then echo 'blood 1.2.4 (local)'
                else echo 'blood 1.2.3 (selected)'; fi ;;
            build) echo build >> calls; cp "$TEST_CLI" "$4" ;;
            *) return 1 ;;
        esac
    }
    export -f blood
    rm calls
    ./build.sh >/dev/null
    ./build.sh >/dev/null
    [[ $(<calls) == build ]]
    touch "$selected/std-store/new"
    ./build.sh >/dev/null
    [[ $(wc -l < calls) -eq 2 ]]
    cp /usr/bin/false "$selected/blood"
    ./build.sh >/dev/null
    [[ $(wc -l < calls) -eq 3 ]]
)
echo "CLI reuse, forced build, lock, input changes, repair and concurrent publication passed"
