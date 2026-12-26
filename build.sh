#!/usr/bin/env bash
# Build all NieR DevBench native artifacts (companion DLL, Vulkan profiler layer and CLI).
set -euo pipefail
base=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
"$base/companion/build.sh"
"$base/layers/build.sh"
cd "$base"
mkdir -p "$base/bin"
work=$(mktemp -d "$base/bin/.build.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
blood build --release -o "$work/devbench"
# Renderer children verify their DevBench ancestor by inode. Preserve that
# identity on repeat builds and coordinate a changed binary with test-nvr,
# build-nvr and sessions using their existing benchmark lock.
if [[ ! -x bin/devbench ]] || ! cmp -s -- "$work/devbench" bin/devbench; then
    lock=${NVR_BENCH_LOCK:-${XDG_RUNTIME_DIR:-/run/user/$UID}/nvr-benchmark.lock}
    exec 9>>"$lock"
    flock -xn 9 || { echo "DevBench is busy. Rebuild when renderer work has finished." >&2; exit 1; }
    mv -f -- "$work/devbench" bin/devbench
    exec 9>&-
fi
echo "NieR DevBench build complete:"
ls -lh "$base/companion/build/xinput1_4.dll" "$base/layers/devbench_prof.so" "$base/layers/devbench_prof.json" "$base/bin/devbench"
