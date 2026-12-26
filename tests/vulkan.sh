#!/usr/bin/env bash
# Keep the synthetic X11 surface at 64x64 even under a tiling compositor.
# Both the filesystem and abstract X11 sockets must be private.
set -euo pipefail
root=$(cd "$(dirname "$0")/.." && pwd -P)
[[ -r "$root/layers/devbench_prof.so" ]] || { echo 'Build the layer first.' >&2; exit 1; }
exec 9>>"${NVR_BENCH_LOCK:-${XDG_RUNTIME_DIR:-/run/user/$UID}/nvr-benchmark.lock}"
flock -xn 9 || { echo 'DevBench is busy.' >&2; exit 1; }
# Expand the child script only inside its private mount and network namespaces.
# shellcheck disable=SC2016
exec bwrap --die-with-parent --unshare-net --unshare-pid --ro-bind / / \
    --tmpfs /tmp --dev-bind /dev /dev --proc /proc --ro-bind "$root" "$root" --chdir "$root" \
    --setenv XDG_RUNTIME_DIR /tmp/runtime --setenv TMPDIR /tmp \
    --unsetenv WAYLAND_DISPLAY --unsetenv XAUTHORITY --setenv DISPLAY :195 -- /bin/bash -c '
    set -euo pipefail
    ulimit -c 0
    [[ ! -e /tmp/.X11-unix ]]
    mkdir -m 700 "$XDG_RUNTIME_DIR"
    mkdir -m 1777 /tmp/.X11-unix
    Xvfb "$DISPLAY" -screen 0 640x480x24 -nolisten tcp -noreset > /tmp/server.log 2>&1 &
    server=$!
    trap "kill $server 2>/dev/null || true; wait $server || true" EXIT
    for _ in {1..50}; do
        if xrandr --listmonitors > /dev/null 2>&1; then
            DEVBENCH_TEST_VULKAN=1 BLOOD_NO_VERDICT_CACHE=1 blood test --release src/vulkan_layer_tests.blood
            exit 0
        fi
        sleep 0.1
    done
    cat /tmp/server.log >&2
    exit 1
'
