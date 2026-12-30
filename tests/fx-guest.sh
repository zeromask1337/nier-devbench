#!/usr/bin/env bash
# Read from stdin over the private SSH master in fx-smoke.sh.
set -euo pipefail
umask 077
share=/home/steamos/MacShare
[[ $USER == steamos && $(uname -m) == aarch64 && $(findmnt -no FSTYPE --target "$share") == virtiofs ]]
[[ -f $share/db/bin/devbench && -f /usr/lib/steamac/layer-release ]]
root=$(mktemp -d "$HOME/fx-smoke.XXXXXXXX")
cd "$root"
cp -R "$share/db" .
steam=$HOME/.local/share/Steam
runtime="$steam/steamapps/common/SteamLinuxRuntime_4-arm64"
proton="$steam/steamapps/common/Proton 11.0 (ARM64)"
game=$steam/steamapps/common/NieRAutomata
for _ in {1..60}; do
    if systemctl --user is-active --quiet gamescope-session.service &&
       [[ -p $HOME/.steam/steam.pipe && -S /tmp/.X11-unix/X1 ]] && pgrep -x steam >/dev/null; then break; fi
    sleep 1
done
systemctl --user is-active gamescope-session.service
# steam.pipe can predate the boot. Wait for the running client's own login.
boot=$(date -d "@$(awk '/^btime / {print $2}' /proc/stat)" '+%F %T')
logged_on() {
    [[ -f "$steam/logs/connection_log.txt" ]] || return 1
    awk -v boot="$boot" 'substr($0,2,19) >= boot && /Logged On/ {ready=1} END{exit !ready}' "$steam/logs/connection_log.txt"
}
for _ in {1..45}; do logged_on && break; sleep 1; done
logged_on || { echo "No automatic Steam login this boot" >&2; exit 1; }
readlink -e "/proc/$(cat ~/.steam/steam.pid)/exe"
[[ -p $HOME/.steam/steam.pipe && -S /tmp/.X11-unix/X1 ]]
getconf GNU_LIBC_VERSION
uname -mr
pacman -Q gamescope xorg-xwayland xorg-server-xvfb bubblewrap systemd libpulse pipewire steam vulkan-tools
systemd-run --user --pipe --wait --quiet true
pactl info | grep 'Server Name'
head -2 "$runtime/VERSIONS.txt"
cat "$proton/version"
ls -d "$game" "$HOME/NVR/arm64"
db/bin/devbench --help >help
grep 'Usage: devbench' help
db/bin/devbench abba --a a --b b --locations flooded_city --motion still --blocks 1 --dry-run >plan
grep -q '"sessions":4' plan
echo 'A: guest CLI and session ready'

mkdir cube
export VK_ADD_LAYER_PATH="$root/db/layers" VK_INSTANCE_LAYERS=VK_LAYER_LOCAL_nier_devbench
export DEVBENCH_CAPTURE_ENABLE=1
(
    export DISPLAY=:0 VK_DRIVER_FILES=/usr/share/vulkan/icd.d/virtio_icd.aarch64.json
    export DEVBENCH_PROF_ANY_PROCESS=1 DEVBENCH_PROF_DIR="$root/cube"
    vulkaninfo >info 2>/dev/null
    grep -E 'deviceName|driverName|driverInfo|timestampValidBits|timestampPeriod' info
    grep -q 'driverName.*venus' info
    echo "$root/cube/cube.ppm" >cube/capture
    timeout 20 vkcube --wsi xcb --width 640 --height 480 --c 90
    [[ -s cube/cube.ppm && -f cube/cube.ppm.done ]]
    awk -F, 'NR > 1 && $5 == 0 {n++} END {print n, "cube presents"; exit(n < 88)}' cube/frames-*.csv
)

# Stage the game and its entire compatdata tree under the disposable guest home.
mkdir game prof
cp "$game/NieRAutomata.exe" db/companion/build/xinput1_4.dll game/
ln -s "$game/data" "$game/steam_api64.dll" game/
echo '09854c2d45d9a72e66357e72f50cee379bb2eafe35b3d64e5e88f4eddc8613fa  game/NieRAutomata.exe' | sha256sum -c -
cp -a --reflink=auto "$steam/steamapps/compatdata/524220" prefix
save="$root/prefix/pfx/drive_c/users/steamuser/Documents/My Games/NieR_Automata"
[[ $(realpath "$save") == "$save" && -f $save/SlotData_0.dat ]]
# This image's old menu settings crash even stock Proton at the title transition.
if [[ -f $save/GameData.dat && $(sha256sum "$save/GameData.dat" | cut -d' ' -f1) == ac0ad6597b5a79e91f267c26e37843de88575cd5bb5dd2510b7a18932759911e ]]; then
    echo "Regenerating known incompatible menu data in the private prefix"
    mv "$save/GameData.dat" "$root/old-GameData.dat"
fi
# Use the same session environment as the SteamOS user services.
cat >launch <<'GAME'
set -eu
root=$PWD
steam=$HOME/.local/share/Steam
runtime="$steam/steamapps/common/SteamLinuxRuntime_4-arm64"
proton="$steam/steamapps/common/Proton 11.0 (ARM64)"
export VK_ADD_LAYER_PATH="$root/db/layers" VK_INSTANCE_LAYERS=VK_LAYER_LOCAL_nier_devbench
export DEVBENCH_CAPTURE_ENABLE=1
export DISPLAY=:1 SDL_VIDEODRIVER=x11 XDG_SESSION_TYPE=x11
unset WAYLAND_DISPLAY
export SteamAppId=524220 SteamGameId=524220 STEAM_COMPAT_APP_ID=524220
export STEAM_COMPAT_CLIENT_INSTALL_PATH="$steam" STEAM_COMPAT_DATA_PATH="$root/prefix"
export STEAM_COMPAT_INSTALL_PATH="$root/game" STEAM_COMPAT_LIBRARY_PATHS="$steam/steamapps"
export STEAM_COMPAT_TOOL_PATHS="$proton:$runtime"
export PRESSURE_VESSEL_FILESYSTEMS_RW="$root" PRESSURE_VESSEL_FILESYSTEMS_RO="$steam/steamapps/common/NieRAutomata"
export PRESSURE_VESSEL_VARIABLE_DIR="$root/vessel"
export WINEDLLOVERRIDES='xinput1_4=n,b' WINEPATH="Z:$root/game" WINEDEBUG=-all
export DEVBENCH_CTRL_LOG="Z:$root/companion.log" DEVBENCH_IPC_PORT=17920
export DEVBENCH_PROF_DIR="$root/prof"
export DXVK_LOG_PATH="$root"
cd game
exec "$runtime/run" -- "$proton/proton" run "$PWD/NieRAutomata.exe"
GAME
systemd-run --user --unit=fx-smoke --collect --working-directory="$root" --property=RuntimeMaxSec=300 \
    bash -c 'exec bash launch >/dev/null 2>&1'
if ! python3 -u "$share/probe.py" guest; then
    systemctl --user is-active fx-smoke || true
    tail -n 1 prof/frames-*.csv 2>/dev/null || true
    exit 1
fi
