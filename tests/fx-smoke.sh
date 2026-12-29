#!/usr/bin/env bash
# Opt-in compatibility probe. Never accept disk, share or VM overrides.
set +x
set -euo pipefail
[[ ${1:-} == --clone-only && ( $# == 1 || ( $# == 2 && $2 == --backend ) ) ]] ||
    { echo "Usage: $0 --clone-only [--backend]" >&2; exit 2; }
[[ $(uname -s) == Darwin && $(uname -m) == arm64 ]] || exit 2
cd "$(dirname "$0")/.."
umask 077
vm='/Applications/FX Steam Launcher.app/Contents/MacOS/steamac-vm'
layer='/Applications/FX Steam Launcher.app/Contents/Resources/steamac-layer.img'
source_disk="$HOME/Library/Application Support/es.fxgam.steamac/steamos.img"
[[ -x $vm && -f $layer && -f $source_disk && ! -L $source_disk && ! $source_disk -ef $layer ]]
if pgrep -x steamac-vm >/dev/null 2>&1; then
    echo 'Stop the running FX Steam Launcher before cloning steamos.img.' >&2
    exit 1
fi
for tool in python3 sshpass ssh timeout; do command -v "$tool" >/dev/null; done
tmp=$(mktemp -d /private/tmp/fx-smoke.XXXXXXXX)
disk=$tmp/steamos-smoke.img
share=$tmp/share
control=$tmp/control
pid=
groups=()
managed=${2:-}
remote() { ssh -F /dev/null -S "$control" -o BatchMode=yes -o ProxyCommand=false steamos@127.0.0.1 "$@"; }
capture_groups() {
    local group existing
    [[ -n $pid ]] || return 0
    while read -r group; do
        [[ -n $group ]] || continue
        for existing in ${groups[@]+"${groups[@]}"}; do
            [[ $existing == "$group" ]] && continue 2
        done
        groups+=("$group")
    done < <(ps -axo pid=,ppid=,pgid= | awk -v vm="$pid" '$1 == vm || $2 == vm {if ($1 == $3) print $3}')
}
cleanup() {
    trap - EXIT
    trap '' INT TERM HUP
    set +eu
    local graceful=0
    capture_groups
    if [[ -S $control ]]; then
        graceful=1
        if [[ -z $managed ]]; then remote 'timeout 5 systemctl --user stop fx-smoke' </dev/null >/dev/null 2>&1; fi
        remote 'systemctl poweroff --no-block' </dev/null >/dev/null 2>&1
        ssh -F /dev/null -S "$control" -O exit steamos@127.0.0.1 >/dev/null 2>&1
    fi
    if [[ -n $pid ]]; then
        if (( graceful )); then
            for _ in {1..24}; do kill -0 "$pid" 2>/dev/null || break; sleep .25; done
        fi
        capture_groups
        kill -TERM "$pid" 2>/dev/null
        for group in "${groups[@]}"; do kill -TERM -- "-$group" 2>/dev/null; done
        for _ in {1..24}; do kill -0 "$pid" 2>/dev/null || break; sleep .25; done
        capture_groups
        kill -KILL "$pid" 2>/dev/null
        for group in "${groups[@]}"; do kill -KILL -- "-$group" 2>/dev/null; done
        wait "$pid" 2>/dev/null
    fi
    rm -rf -- "$tmp" || exit 1
    for group in "${groups[@]}"; do
        for _ in {1..8}; do kill -0 -- "-$group" 2>/dev/null || break; sleep .25; done
        if kill -0 -- "-$group" 2>/dev/null; then
            echo "VM helper group $group still present" >&2
            exit 1
        fi
    done
}
trap cleanup EXIT
trap 'exit 130' INT TERM HUP
[[ $(stat -f %d "$tmp") == "$(stat -f %d "$source_disk")" ]]
volume=$(diskutil info "$(df -P "$tmp" | awk 'END{print $1}')")
grep -Eq 'File System Personality: +APFS' <<< "$volume"
mkdir "$share"
[[ -x bin/devbench && -x build/linux-arm64/bin/devbench ]]
cp -R build/linux-arm64 "$share/db"
cp tests/fx-probe.py "$share/probe.py"
port=$(python3 - <<'PYTHON'
import socket
with socket.socket() as tunnel, socket.socket() as ssh:
    tunnel.bind(("127.0.0.1", 17920))
    ssh.bind(("127.0.0.1", 0))
    print(ssh.getsockname()[1])
PYTHON
)
# Bound cp in case a failed APFS clone falls back to copying the whole image.
timeout 10 /bin/cp -c "$source_disk" "$disk"
[[ -f $disk && ! -L $disk && ! $source_disk -ef $disk ]]
unset password
password=$("$vm" --ssh-password "$disk" 2>/dev/null | awk 'tolower($1)=="password" {print $2}')
[[ -n $password ]]
python3 -c 'import os,sys; os.setsid(); os.execv(sys.argv[1], sys.argv[1:])' \
    "$vm" --disk "$disk" --disk "$layer:ro" --headless --ssh-port "$port" --share "$share" \
    --share-mount /home/steamos/MacShare --no-share-library --no-lan-remote-play \
    --vulkan-driver kosmickrisp --log "$tmp/vm.log" > /dev/null 2>&1 &
pid=$!
echo "Booting private clone $tmp (pid $pid)"
for _ in {1..45}; do
    kill -0 "$pid"
    capture_groups
    if timeout 10 sshpass -d 3 ssh -F /dev/null -M -S "$control" -fN \
        -o ConnectTimeout=3 -o ServerAliveInterval=5 -o ServerAliveCountMax=2 \
        -o ExitOnForwardFailure=yes -o StrictHostKeyChecking=accept-new \
        -o UserKnownHostsFile="$tmp/known_hosts" -o PreferredAuthentications=password \
        -L 127.0.0.1:17920:127.0.0.1:17920 -p "$port" steamos@127.0.0.1 3<<<"$password" 2>/dev/null; then break; fi
    sleep 1
done
unset password
capture_groups
[[ -S $control ]] || { echo 'SSH startup failed' >&2; exit 1; }
if [[ $# == 2 ]]; then
    remote 'timeout 600 python3 -u -' < tests/fx-backend.py
else
    remote 'timeout 285 bash -s' < tests/fx-guest.sh
fi
if grep -Eiq '(timestamp|counter).*heap.*(overflow|exhausted|full)' "$tmp/vm.log"; then
    echo 'Timestamp heap exhaustion in VM console' >&2
    exit 1
fi
out=$(mktemp -d "$PWD/build/fx-result.XXXXXXXX")
cp -R "$share/result/." "$out/"
echo "Private output $out"
if [[ $# == 1 ]]; then python3 -u tests/fx-probe.py host "$out"; fi
