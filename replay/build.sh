#!/usr/bin/env bash
# Optional DevBench frame diagnostics. Never packaged with NVR.
set -euo pipefail
cd "$(dirname "$0")"
case "${1-}" in
    ""|--check) ;;
    *) echo "usage: ./replay/build.sh [--check]" >&2; exit 2 ;;
esac
mkdir -p build
work=$(mktemp -d "$PWD/build/frames.XXXXXXXX")
server=
prefix=
cleanup() {
    # Wine writes the registry as its private server exits.
    if [[ -n $server ]]; then "$server" -w; fi
    if [[ -n $prefix ]]; then rm -rf -- "$prefix"; fi
    rm -rf -- "$work"
}
trap cleanup EXIT
cxx=${CXX_WIN:-x86_64-w64-mingw32-g++}
args=(-std=c++17 -Wall -Wextra -Werror -O2 -static)
dll=("${args[@]}" -shared -Wl,--no-insert-timestamp -s)
"$cxx" "${dll[@]}" dxgi.def -o "$work/dxgi.dll"
"$cxx" "${dll[@]}" -DNOMINMAX proxy.cpp resources.cpp commands.cpp d3d11.def -ldxguid -luuid -luser32 -o "$work/d3d11.dll"

if [[ ${1-} == --check ]]; then
    # The fixtures implement COM locally. No renderer or game is loaded.
    wine=${DEVBENCH_TEST_WINE:-wine}
    # Wine creates drive symlinks. Keep them outside Blood's package scan.
    prefix=$(mktemp -d "${TMPDIR:-/tmp}/devbench-frame.XXXXXXXX")
    export WINEPREFIX="$prefix" WINEDEBUG=-all
    server=$(dirname "$(command -v "$wine")")/wineserver
    if [[ ! -x $server ]]; then server=$(command -v wineserver); fi
    sources=(resources.cpp)
    for name in resources commands wrappers; do
        if [[ $name == commands ]]; then sources+=(commands.cpp); fi
        "$cxx" "${args[@]}" -DNOMINMAX -I. "${sources[@]}" tests/"$name"*.cpp \
            -ldxguid -luuid -o "$work/$name.exe"
        # A wrapper that returns before running the fixture cannot pass.
        (cd "$work" && DEVBENCH_PROF_DIR="$work" "$wine" "$work/$name.exe" "Z:$work/$name.passed")
        [[ -s "$work/$name.passed" ]] || { echo "Missing Win64 $name completion marker" >&2; exit 1; }
        echo "PASS: $name"
    done
fi
mv -f "$work/dxgi.dll" "$work/d3d11.dll" build/
