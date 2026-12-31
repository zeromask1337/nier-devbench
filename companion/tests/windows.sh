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
# Check every tick, all four headers and the exact rotation boundaries.
awk -F, '
    FNR == 1 {
        if (tick != segments * 80000) exit 1
        ++segments
        if (NR == 1) header = $0
        if ($0 != header || $1 != "tick" || NF != 22) exit 1
        next
    }
    { ++tick }
    NF != 22 || $1 != tick || $2 != tick * 10 || $3 != 1 || $4 != 5 { exit 1 }
    END { if (tick != 250001 || segments != 4 || NR != 250005) exit 1 }
' cpu.csv cpu.csv.1 cpu.csv.2 cpu.csv.3
[[ ! -e cpu.csv.4 ]]
echo "Windows companion callbacks and DLL load passed"
echo "Windows CPU writer verified 250,001 rows across four segments"
python3 - <<'PY'
import json
from pathlib import Path
doc = json.loads(Path("rt.json").read_text())
assert doc["setup_calls"] == doc["setup_success"] == 1
assert doc["target_count"] == 1026 and len(doc["targets"]) == 1024
assert [(r["target_id"], r["kind"], r["logical_bytes"]) for r in doc["targets"][:3]] == [
    (1, "primary", 262144), (2, "primary", 262144), (2, "resolve", 65536)]
assert doc["targets"][1]["target_logical_bytes"] == 327680 and doc["targets"][1]["target_logical_mib"] == 0.3125
assert doc["totals"]["targets"]["known_logical_bytes"] == 589824 + 1024 * 262144
assert doc["totals"]["targets"]["detail_dropped"] == 3
assert doc["totals"]["targets"]["factory_failures"] == doc["totals"]["dds"]["factory_failures"] == 1
assert len(doc["dds"]) == 16 and {r["sample_quality"]: r["count"] for r in doc["dds"]}[7] == 2
assert doc["totals"]["dds"]["known_logical_mib"] == 1.125 and doc["totals"]["dds"]["detail_dropped"] == 1
assert Path("rt.json").stat().st_size <= 2 * 1024 * 1024
depth = doc["depth_copy"]
assert doc["schema"] == 2 and depth["copy_calls"] == 259 and depth["same_resource"] == 1
assert depth["nonnull_source"] == depth["nonnull_destination"] == 257
assert depth["inferred_get_resource_calls"] == 518 and depth["inferred_unreleased_in_function"] == 514
assert depth["net_leak"] is None and depth["static_release_calls_in_function"] == 0
refs = depth["observed_refcounts"]
assert refs["stride"] == 64 and refs["scope"] == "per_role_diagnostic_returns"
assert refs["same_object_across_samples"] is None
for role in (refs["source"], refs["destination"]):
    assert role["samples"] == 4 and role["skipped"] == 1 and role["pending"] == 0
assert refs["source"]["inconsistent_pairs"] == 0 and refs["destination"]["inconsistent_pairs"] == 1
assert refs["source"]["add_ref"] == dict(first=8, last=7, min=5, max=10)
assert refs["source"]["release"] == dict(first=7, last=6, min=4, max=9)
assert refs["destination"]["add_ref"] == dict(first=4, last=7, min=0, max=7)
assert refs["destination"]["release"] == dict(first=3, last=6, min=0, max=6)
print("Windows RT and DDS callbacks, depth copy and repeated snapshots verified")
PY
