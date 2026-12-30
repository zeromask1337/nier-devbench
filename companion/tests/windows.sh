#!/usr/bin/env bash
# Called by build.sh --check in its private directory. Use a disposable
# prefix and home, with no inherited game flags, Steam, display or DLL path.
set -euo pipefail
wine=$(realpath "$1")
server="$(dirname "$wine")/wineserver"
[[ -x $wine && -x $server ]] || { echo "Expected wine and wineserver together" >&2; exit 1; }
scratch=$(mktemp -d "${TMPDIR:-/tmp}/devbench-control.XXXXXXXX")
clean=(env -i "HOME=$scratch/home" "XDG_RUNTIME_DIR=$scratch/runtime" "WINEPREFIX=$scratch/prefix" "PATH=/usr/bin:/bin"
    'WINEDLLOVERRIDES=winemenubuilder.exe,mscoree,mshtml=d' 'WINEDEBUG=-all')
cleanup() {
    "${clean[@]}" timeout 15 "$server" -w || "${clean[@]}" timeout 5 "$server" -k || true
    rm -rf -- "$scratch"
}
trap cleanup EXIT
mkdir -m 700 "$scratch/home" "$scratch/runtime"
cp check.exe "$scratch"
cp xinput1_4.dll "$scratch/devbench-test.dll"
cd "$scratch"
"${clean[@]}" timeout 75 "$wine" ./check.exe
# Check every tick and the second header, including the default rollover.
awk -F, '
    FNR == 1 {
        if (NR == 1) header = $0
        if ($0 != header || $1 != "tick" || NF != 22) exit 1
        next
    }
    { ++tick }
    NF != 22 || $1 != tick || $2 != tick * 10 || $3 != 1 || $4 != 5 { exit 1 }
    FILENAME == "cpu.csv" && tick > 80000 { exit 1 }
    FILENAME == "cpu.csv.1" && tick != 80001 { exit 1 }
    END { if (tick != 80001 || NR != 80003) exit 1 }
' cpu.csv cpu.csv.1
[[ ! -e cpu.csv.2 ]]
echo "Windows companion callbacks and DLL load passed"
echo "Windows CPU writer verified 80,001 rows and the default rotation boundary"
