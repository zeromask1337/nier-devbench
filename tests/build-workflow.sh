#!/usr/bin/env bash
set -euo pipefail
base=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)
# shellcheck source=tools/build-cache.sh
source "$base/tools/build-cache.sh"
tmp=$(mktemp -d)
trap 'rm -rf -- "$tmp"' EXIT
cd "$tmp"
mkdir -p companion layers tools bin
cp "$base/build.sh" .
cp "$base/tools/build-cache.sh" tools/
cp "$base/companion/build.sh" companion/
cp "$base/layers/build.sh" layers/
export NVR_BENCH_LOCK="$tmp/benchmark lock"
export PATH="$tmp/bin:$PATH"
cat > bin/blood <<'EOF'
#!/usr/bin/env bash
set -eu
[[ $1 == build && $2 == --release && $3 == -o ]]
[[ $BLOOD_TOOLCHAIN == 0.0.24 && -z ${BLOOD_TOOLCHAIN_ACTIVE:-} ]]
source tools/build-cache.sh
exec 6>>"$NVR_BENCH_LOCK"
if lock_fd -x -n 6; then exit 1; fi
touch "$4"
EOF
chmod +x bin/blood
exec 8>>"$NVR_BENCH_LOCK"
lock_fd -x 8
for target in ./build.sh ./companion/build.sh ./layers/build.sh; do
    if "$target" 8>&- >log 2>&1; then exit 1; fi
    grep -q 'Cannot acquire' log
done
if ./build.sh --cli-only 8>&- >log 2>&1; then exit 1; fi
grep -q 'Cannot acquire' log
if ./build.sh --target linux-arm64 8>&- >log 2>&1; then exit 1; fi
grep -q 'Cannot acquire' log
lock_fd -u 8
[[ ! -e bin/devbench && ! -d companion/build && ! -e layers/devbench_prof.so ]]
if ./build.sh --cli-only unexpected >log 2>&1; then exit 1; fi
grep -q 'Usage' log
if ./build.sh --unknown >log 2>&1; then exit 1; fi
grep -q 'Usage' log
BLOOD_TOOLCHAIN_ACTIVE=1 BLOOD_TOOLCHAIN=local ./build.sh --cli-only
[[ -f bin/devbench && ! -d companion/build && ! -e layers/devbench_prof.so ]]
lock_fd -x -n 8
echo "CLI-only mode and benchmark exclusion for all build entry points passed"
