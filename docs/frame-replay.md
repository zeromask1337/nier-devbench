# Fixed-frame renderer diagnostics

Use this check when two visits to the same location show different enemies,
weather, particles or poses. DevBench can feed **one recorded frame** to
each build and measure how quickly it renders. A separate capture of the
game's original back buffer lets you check reconstruction before drawing
conclusions about the builds.

A still records a frame at the pinned camera. For `orbit360`, the runner
requests a frame 37.5% into the requested motion time. The key names the
source camera action. The benchmark repeats the selected frame with the
camera fixed. Use a separate live `abba --strict-scene` run for gameplay
FPS, camera movement, temporal stability or simulation costs.

## Prepare a recording

Use a private Linux NVIDIA DevBench checkout, two named native 2560×1440
NVR builds and the usual isolated prefix. This diagnostic uses native
resolution, disables the optional FSR menu edit to the private game
executable and requires any staged optimizer host to report a matching
Steam hash, matching code sites and zero active patches. Run `./replay/build.sh` in
DevBench with MinGW-w64. The optional `./replay/build.sh --check` also
runs both Win64 COM fixtures in a temporary Wine prefix. Set
`DEVBENCH_TEST_WINE` if Wine is outside PATH.

Keep several GiB free per view. A command stream can contain shaders,
textures and other game assets. Keep the .ndb files and images private.
Use trusted local recordings from the same game and tool revision.
Receipts detect changes to local files. They do not authenticate a
recording from another machine.

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
SRC="$HOME/Projects/nier-vulkan-renderer"
ROOT="$HOME/.local/state/nier-devbench"
WORK=$(mktemp -d "$ROOT/frames-XXXXXXXX")
"$DB" sweep --build "$BASE" --locations desert_center --motion still,orbit360 \
  --seconds 6 --warmup 2 --hold-enemies --profile-only --profile-draws \
  --record-frames --out "$WORK/input"
# Use the ID printed by the sweep as RECORD.
"$DB" verify "$RECORD" --command sweep --src "$SRC" --build "$BASE"
```

Every view gets a command stream and an independent `.reference.png`
from the game, both bound to the sweep receipt. Recording includes CPU
readbacks and deliberately stalls the game. Timings from this step cannot
be compared as FPS. The regular profiler burst precedes the recording.

## Check the reconstruction

```bash
"$DB" sweep --build "$BASE" --locations desert_center --motion still,orbit360 \
  --replay-frames "$RECORD" --seconds 4 --warmup 3 --profile-draws --capture \
  --out "$WORK/check"
"$DB" verify "$CHECK" --command sweep --src "$SRC" --build "$BASE"
for motion in still orbit360; do
  key=desert_center_$motion
  "$DB" diff --metrics-only --label-a Game --label-b Replay \
    "$WORK/input/$key.reference.png" "$WORK/check/00_$key.png" \
    --out "$WORK/diff-$motion"
  # Verify each printed ID with "$DB" verify "$ID" --command diff.
done
```

Require matching resolution and inspect `pct_diff_gt_2` and `max_delta`
in every verified comparison. A zero command exit only means the diff
ran. A view that fails reconstruction cannot establish visual parity.

## Compare the same input

```bash
"$DB" abba --a "$BASE" --b "$TAG" --blocks 2 --locations desert_center \
  --motion still,orbit360 --seconds 12 --warmup 15 --replay-frames "$RECORD" \
  --profile --capture --out "$WORK/pair"
"$DB" verify "$PAIR" --command abba --src "$SRC" --build "$BASE"
"$DB" verify "$PAIR" --command abba --src "$CANDIDATE_SRC" --build "$TAG"
"$DB" compare --strict --json "$WORK/pair/summary.json"
"$DB" verify "$COMPARISON" --command compare
```

Supply the same recording ID to both arms. Check the per-view deltas
as well as the geometric mean. Strict comparison checks sample coverage
and integrity. The ±0.3% performance decision is separate. Use the actual
`capture` fields for [visual regression](visual-regression.md). Keep
the two phases separate. They are snapshots, so a temporal flicker
assessment would have no meaning.

## Implementation and scope

The recorder runs in the private NVR staging directory. Its D3D11 and
DXGI adapters forward to that build. The recorder tracks initial context
state, device creations, dynamic uploads, draw calls and copies. Dynamic
buffer writes can span Present. The stream records the data when the
game unmaps the buffer. Polls of queries produced in prior frames do
not have a producing command in this frame. Game decisions from their
results are already reflected in the recorded draw calls.

During playback the candidate's own DXGI loader creates a real swapchain
on the game's device. No companion or gameplay loop runs. The recording
is loaded before the timing window, then the renderer repeats its commands.
The GPU gate, profiler, protected-file checks and host status audit still
apply. If a separate GPU client causes a rejected window, replay
discards the window and requires three clean probes before starting
a fresh one. At most two such restarts are allowed. The summary keeps
rejected attempts and their recovery probes. Clock failures, compilers
and persistent activity cannot use this recovery path.

Playback uses a single immediate context. The format does not
represent arbitrary command lists or all possible D3D11 applications.
Multisampled attachments cannot be copied to CPU staging. Their contents
must be produced by the frame. Resources persist between repetitions,
so the test against the original back buffer is essential.

The optional adapters are confined to DevBench. They never enter an NVR
build, Steam installation or personal save. Normal runs use the existing
launcher path. Replay carries the source ID in the summary, comparisons
and HTML report. It is excluded from gameplay history and live scene
qualification.
