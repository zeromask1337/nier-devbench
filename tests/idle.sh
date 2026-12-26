#!/usr/bin/env bash
# Exercise the Blood layer's idle ABI and both cached compilation outputs.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd -P)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
mkdir "$tmp/layers" "$tmp/broken" "$tmp/tools"
cp "$root/tools/build-cache.sh" "$tmp/tools/"
cd "$tmp/layers"
cp -R "$root"/layers/{build.sh,layer.map,package.blood,registry.ld,src} .
./build.sh
"${CXX:-g++}" -std=c++20 -O2 -Wall -Wextra -Werror -pthread "$root/tests/idle.cpp" build/idle.o -o fixture
./fixture
sha256sum devbench_prof.so build/idle.{key,o} build/profiler.{key,a} > previous
idle=$(stat -c %i build/idle.o)
archive=$(stat -c %i build/profiler.a)
# The link must run even on a hit, without rebuilding either input.
rm devbench_prof.so
BLOOD_JOBS=1 ./build.sh
[[ $(stat -c %i build/idle.o) == "$idle" && $(stat -c %i build/profiler.a) == "$archive" ]]
sha256sum --check --quiet previous

# Force both Blood builds. Only the shard containing the idle definition
# should reach llvm-link, and both rebuilt files must be byte-identical.
rm build/{idle,profiler}.key
(
    # shellcheck disable=SC2329 # The child build script invokes this function.
    llvm-link() {
        echo "$#" >> link-count
        command llvm-link "$@"
    }
    export -f llvm-link
    ./build.sh
)
[[ $(<link-count) == 1 ]]
[[ $(stat -c %i build/idle.o) != "$idle" && $(stat -c %i build/profiler.a) != "$archive" ]]
sha256sum --check --quiet previous

# The explicit force option rebuilds both files without regenerating
# cache keys. A normal build may reuse the fresh bytes after verification.
idle=$(stat -c %i build/idle.o)
archive=$(stat -c %i build/profiler.a)
DEVBENCH_FORCE_REBUILD=1 ./build.sh
[[ $(stat -c %i build/idle.o) != "$idle" && $(stat -c %i build/profiler.a) != "$archive" ]]
sha256sum --check --quiet previous
idle=$(stat -c %i build/idle.o)
archive=$(stat -c %i build/profiler.a)
./build.sh
[[ $(stat -c %i build/idle.o) == "$idle" && $(stat -c %i build/profiler.a) == "$archive" ]]

# Cache hits still validate the idle object's imports.
ln -s /bin/false "$tmp/broken/llvm-nm"
if PATH="$tmp/broken:$PATH" ./build.sh > symbol.log 2>&1; then
    echo 'Skipped symbol validation on a cache hit' >&2
    exit 1
fi
grep -q 'idle lookup must depend only' symbol.log
sha256sum --check --quiet previous

# Blood discovers new sources outside src as well.
printf 'invalid source\n' > extra.blood
if ./build.sh > extra.log 2>&1; then
    echo 'Reused the archive despite an invalid new source' >&2
    exit 1
fi
grep -q extra.blood extra.log
rm extra.blood
sha256sum --check --quiet previous

# Repair only the damaged artifact, including when two builders race.
printf 'damaged\n' > build/idle.o
./build.sh
[[ $(stat -c %i build/profiler.a) == "$archive" ]]
sha256sum --check --quiet previous
idle=$(stat -c %i build/idle.o)
printf 'damaged\n' > build/profiler.a
./build.sh &
other=$!
./build.sh
wait "$other"
[[ $(stat -c %i build/idle.o) == "$idle" ]]
sha256sum --check --quiet previous

# A missing entry point must leave the last successful build intact.
sed -i 's/"db_idle_ir"/"db_idle_missing"/' src/vk_dispatch.blood
if ./build.sh > missing.log 2>&1; then
    echo 'Unexpectedly accepted a missing idle lookup' >&2
    exit 1
fi
grep -q 'Expected exactly one Blood IR shard' missing.log
sha256sum --check --quiet previous
cp "$root/layers/src/vk_dispatch.blood" src/

# An unexpected memory order must invalidate the cache and stop the link.
# Preserve the previously published layer and last known good object.
sed -i '/VK.add(line/s/, RELAXED)/, ACQUIRE)/' src/vk_dispatch.blood
if ./build.sh > negative.log 2>&1; then
    echo 'Unexpectedly accepted a different idle increment order' >&2
    exit 1
fi
grep -q 'Unexpected Blood idle lookup IR' negative.log
sha256sum --check --quiet previous
cp "$root/layers/src/vk_dispatch.blood" src/

# Change the archive outside the lookup. A failed link must publish neither
# new inputs nor a new library. A retry must pick up the changed constant.
sed -i 's/DEVBENCH_PROF_DIR/DEVBENCH_TEST_NEW_DIR/g' src/vk_loader.blood
echo 'invalid linker map' > layer.map
if ./build.sh > link.log 2>&1; then
    echo 'Unexpectedly linked with an invalid version script' >&2
    exit 1
fi
sha256sum --check --quiet previous
cp "$root/layers/layer.map" .
./build.sh
grep -aq DEVBENCH_TEST_NEW_DIR devbench_prof.so
echo 'Idle lookup, collisions, archive and object reuse, repair, compiler and link guards passed'
