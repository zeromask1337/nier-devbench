#!/usr/bin/env bash
# Exercise the installed CLI from outside its checkout with synthetic inputs.
set -euo pipefail
base=$(cd "$(dirname "$0")/.." && pwd -P)
cli=$base/bin/devbench
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
# /var and /tmp are symlinks on Darwin. The evidence store requires a
# canonical directory, just as it does on the Linux runner.
root=$(pwd -P)
export HOME="$root/home"
unset NVR_DEVBENCH_STATE_ROOT
mkdir -p "$HOME" run
"$cli" --help > help
grep -q 'Usage: devbench' help

recorded() {
    "$cli" "$@" > "$1.out" 2> receipt || { cat receipt >&2; return 1; }
    local id
    id=$(awk '/^DevBench evidence / {print $3}' receipt)
    [[ -f ${NVR_DEVBENCH_STATE_ROOT:-$HOME/.local/state/nier-devbench}/evidence/$id.json ]]
    "$cli" verify "$id" --command "$1" > "$1.verified"
}
printf 'P6\n1 1\n255\nabc' > frame.ppm
recorded analyze capture frame.ppm --out frame.png
grep -q 'frame.png' analyze.verified
printf 'changed' >frame.png
if "$cli" verify "$(awk '/^DevBench evidence / {print $3}' receipt)" --command analyze 2>/dev/null; then
    echo 'Verification accepted a changed PNG' >&2
    exit 1
fi
png=$base/assets/nier-devbench.png
recorded diff "$png" "$png" --metrics-only --out metrics
[[ -s metrics/comparison.json && $(find metrics -type f) == metrics/comparison.json ]]

export NVR_DEVBENCH_STATE_ROOT="$root/custom state"
echo 'NVR coverage programs=5 fallback=1' > fixture.log
recorded analyze counters --stderr fixture.log
cat > run/summary.json <<'JSON'
{"command":"abba","results":[
  {"build":"a","session":"s0","arm":"a","location":"park","fps":100},
  {"build":"b","session":"s1","arm":"b","location":"park","fps":120},
  {"build":"b","session":"s2","arm":"b","location":"park","fps":120},
  {"build":"a","session":"s3","arm":"a","location":"park","fps":100}
]}
JSON
recorded compare run --strict
grep -q '+20.00%' compare.out
recorded report run
grep -q '+20.00%' "$(cat report.out)"
echo 'Offline help, PNG conversion, metrics, counters, comparison, HTML and five verified receipts passed'
