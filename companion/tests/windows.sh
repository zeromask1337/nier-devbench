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


def check_depth(snapshot, calls):
    assert snapshot["schema"] == 3
    d = snapshot["depth_copy"]
    assert d["copy_calls"] == calls and d["same_resource"] == 1
    assert d["inferred_get_resource_calls"] == 2 * calls
    assert d["inferred_unreleased_in_function"] == d["nonnull_source"] + d["nonnull_destination"]
    assert d["net_leak"] is None and d["static_release_calls_in_function"] == 0
    refs, life = d["observed_refcounts"], d["object_lifetimes"]
    assert refs["stride"] == 1 and refs["scope"] == "per_role_diagnostic_returns"
    assert life["identity"] == "d3d11_private_data" and life["capacity"] == 64
    objects = {o["object_id"]: o for o in life["objects"]}
    assert len(objects) == len(life["objects"]) <= life["tags_issued"] <= 64
    for role in ("source", "destination"):
        r = refs[role]
        assert r["samples"] + r["skipped"] + r["pending"] == d["nonnull_" + role]
        assert sum(o[role] for o in objects.values()) + life["unidentified_" + role] == r["samples"] + r["skipped"]
    for o in objects.values():
        assert o["get_resource_results"] == o["source"] + o["destination"]
        assert o["samples"] + o["skipped"] + o["both_roles"] == o["get_resource_results"]
    return refs, life, objects


def snapshot(name, calls):
    return check_depth(json.loads(Path("rt-" + name + ".json").read_text()), calls)


refs, life, objects = snapshot("clean", 131)
assert refs["source"]["same_object_across_samples"] is True
assert refs["destination"]["same_object_across_samples"] is False
assert life["tags_issued"] == 2
assert objects[1]["source"] == 130 and objects[1]["destination"] == objects[1]["both_roles"] == 1
assert objects[1]["release"] == dict(first=2, last=132, min=2, max=132)
assert objects[2]["add_ref"] == dict(first=3, last=131, min=3, max=131)
for o, delta in [(objects[1], 130), (objects[2], 128)]:
    assert o["matches_get_resource_growth"] is True and o["strictly_increasing"] is True
    assert o["release_delta"] == o["results_after_first_copy"] == delta
    assert o["exact_steps"] == o["samples"] - 1
_, life, objects = snapshot("reused", 135)
assert life["tags_issued"] == 3 and objects[2]["last_copy"] == 129
assert objects[1]["release_delta"] == 131 and objects[1]["matches_get_resource_growth"] is True
o = objects[3]
assert o["first_copy"] == 132 and o["last_copy"] == 134 and o["release_delta"] == -2
assert o["decreases"] == o["unchanged"] == 1
assert o["strictly_increasing"] is False and o["matches_get_resource_growth"] is False
refs, _, objects = snapshot("opaque", 139)
assert objects[4]["inconsistent_pairs"] == 1 and objects[4]["release"]["first"] == 0
assert objects[5]["samples"] == 0 and objects[5]["skipped"] == 2 and objects[5]["release"] is None
assert all(objects[i]["strictly_increasing"] is None for i in (4, 5))
refs, _, objects = snapshot("pending", 140)
assert refs["source"]["pending"] == refs["destination"]["pending"] == 1
assert objects[1]["matches_get_resource_growth"] is None
refs, life, objects = check_depth(doc, 206)
assert refs["source"]["skipped"] == 3 and refs["destination"]["inconsistent_pairs"] == 1
assert refs["source"]["pending"] == refs["destination"]["pending"] == 0
assert refs["source"]["same_object_across_samples"] is None
assert life["unidentified_source"] == life["unidentified_destination"] == 4
assert life["contended_results"] == life["capacity_dropped"] == 1 and life["tag_errors"] == 6
assert life["tags_issued"] == 64 and set(objects) == set(range(1, 65)) - {6, 7}
assert objects[1]["last_copy"] == 206 and objects[1]["matches_get_resource_growth"] is None
print("Windows RT and DDS callbacks, depth copy and repeated snapshots verified")
PY
# Let the host test validate the DLL's exact output with the receipt reader.
if [[ -n ${DEVBENCH_TEST_RT_EXPORT:-} ]]; then
    mkdir -m 700 -- "$DEVBENCH_TEST_RT_EXPORT"
    cp rt{,-clean,-reused,-opaque,-pending}.json "$DEVBENCH_TEST_RT_EXPORT/"
fi
