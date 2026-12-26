#!/usr/bin/env bash
# Offline regression checks for CLI publication.
set -euo pipefail
base=$(cd "$(dirname "$0")/.." && pwd -P)
temp=$(mktemp -d)
trap 'rm -rf -- "$temp"' EXIT
cd "$temp"

# An identical CLI can be built while test-nvr holds the shared lock. A
# different one can only replace it after the lock has been released.
mkdir bin layers companion
cp "$base/build.sh" .
ln -s /bin/true layers/build.sh
ln -s /bin/true companion/build.sh
mkdir companion/build
touch companion/build/xinput1_4.dll layers/devbench_prof.{so,json}
cat > bin/blood <<'EOF'
#!/usr/bin/env bash
set -eu
[[ $1 == build && $2 == --release && $3 == -o ]]
cp "$TEST_CLI" "$4"
EOF
chmod +x bin/blood
export PATH="$PWD/bin:$PATH" NVR_BENCH_LOCK="$PWD/test.lock" TEST_CLI=/bin/true
./build.sh >/dev/null
inode=$(stat -c '%i' bin/devbench)
flock -s test.lock ./build.sh >/dev/null
[[ $(stat -c '%i' bin/devbench) == "$inode" ]]
export TEST_CLI=/bin/false
if flock -s test.lock ./build.sh >blocked.log 2>&1; then exit 1; fi
grep -q 'DevBench is busy' blocked.log
cmp bin/devbench /bin/true
./build.sh >/dev/null
cmp bin/devbench /bin/false
echo "CLI publication checks passed"
