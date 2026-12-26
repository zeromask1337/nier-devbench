#!/usr/bin/env bash
# Build the actual idle lookup, then exercise its ABI and build guards.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd -P)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
cp -R "$root"/layers/{build.sh,layer.map,package.blood,registry.ld,src} .
./build.sh
"${CXX:-g++}" -std=c++20 -O2 -Wall -Wextra -Werror -pthread "$root/tests/idle.cpp" build/idle.o -o fixture
./fixture
sha256sum devbench_prof.so build/idle.{key,o} > previous
inode=$(stat -c %i build/idle.o)
./build.sh
[[ $(stat -c %i build/idle.o) == "$inode" ]]
sha256sum --check previous
printf 'damaged\n' > build/idle.o
./build.sh
sha256sum --check previous

# An unexpected memory order must invalidate the cache and stop the link.
# Preserve the previously published layer and last known good object.
sed -i '/VK.add(line/s/, RELAXED)/, ACQUIRE)/' src/vk_dispatch.blood
if ./build.sh > negative.log 2>&1; then
    echo 'Unexpectedly accepted a different idle increment order' >&2
    exit 1
fi
grep -q 'Unexpected Blood idle lookup IR' negative.log
sha256sum --check previous
echo 'Idle lookup, colliding counters, reuse, corruption and compiler guards passed'
