#!/usr/bin/env bash
# Exercise the shared layer on Linux or a native test archive on macOS.
# Only Vulkan headers are needed. All generated logs stay in a private cwd.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd -P)
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
include=()
if [[ $OSTYPE == darwin* ]]; then
    layer=$tmp/profiler.a
    if [[ -d /opt/homebrew/include/vulkan ]]; then include=(-I/opt/homebrew/include); fi
    (cd "$root/layers" && BLOOD_TOOLCHAIN=0.0.24 blood build telemetry --release --emit staticlib --rt-prefix db_runtime -o "$layer")
else
    layer=$root/layers/devbench_prof.so
    [[ -r "$layer" ]] || { echo 'Build the layer first with ./layers/build.sh.' >&2; exit 1; }
fi
cd "$tmp"
"${CXX:-c++}" -std=c++20 -Wall -Wextra -Werror -Wno-missing-field-initializers "${include[@]}" \
    "$root/tests/vulkan-samples.cpp" "$layer" -o fixture
./fixture
