#!/usr/bin/env bash
# Called by build.sh --check in its private directory. Use a disposable
# prefix and home, with no inherited game flags, Steam, display or DLL path.
set -euo pipefail
wine=$(realpath -e -- "$1")
server="$(dirname "$wine")/wineserver"
[[ -x $wine && -x $server ]] || { echo "Expected wine and wineserver together" >&2; exit 1; }
scratch=$(mktemp -d "${TMPDIR:-/tmp}/devbench-control.XXXXXXXX")
clean=(env -i "HOME=$scratch/home" "WINEPREFIX=$scratch/prefix" "PATH=/usr/bin:/bin"
    'WINEDLLOVERRIDES=winemenubuilder.exe,mscoree,mshtml=d' 'WINEDEBUG=-all')
cleanup() {
    "${clean[@]}" timeout 15 "$server" -w || "${clean[@]}" timeout 5 "$server" -k || true
    rm -rf -- "$scratch"
}
trap cleanup EXIT
mkdir "$scratch/home"
cp check.exe "$scratch"
cp xinput1_4.dll "$scratch/devbench-test.dll"
cd "$scratch"
"${clean[@]}" timeout 75 "$wine" ./check.exe
echo "Windows companion callbacks and DLL load passed"
