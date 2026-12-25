#!/usr/bin/env bash
# Build all NieR DevBench native artifacts (companion DLL, Vulkan profiler layer and CLI).
set -euo pipefail
base=$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd -P)
"$base/companion/build.sh"
"$base/layers/build.sh"
cd "$base"
mkdir -p "$base/bin"
blood build --release -o "$base/bin/devbench"
echo "NieR DevBench build complete:"
ls -lh "$base/companion/build/xinput1_4.dll" "$base/layers/devbench_prof.so" "$base/layers/devbench_prof.json" "$base/bin/devbench"
