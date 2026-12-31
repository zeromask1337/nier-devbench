#!/usr/bin/env bash
# Optional DevBench frame recorder. Never packaged with NVR.
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build
cxx=${CXX_WIN:-x86_64-w64-mingw32-g++}
args=(-std=c++17 -Wall -Wextra -O2 -static -shared -Wl,--no-insert-timestamp -s)
"$cxx" "${args[@]}" dxgi.def -o build/dxgi.dll
"$cxx" "${args[@]}" -DNOMINMAX proxy.cpp resources.cpp commands.cpp d3d11.def -ldxguid -luuid -luser32 -o build/d3d11.dll
