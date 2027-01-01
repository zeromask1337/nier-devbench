# Live engine trials

These diagnostics exercise the live D3D11 producer. Frame replay starts
after the engine has already submitted its commands. It cannot test the
depth-copy ownership fix, visibility decisions or engine CPU work.

## Prepare a trial

Use the absolute renderer root for `SRC`. Choose a fresh name for `TAG`.
Run the NVIDIA and DXVK checks on Oasis. Substitute each command's full
evidence ID in the following verification command.

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
SRC="$(git rev-parse --show-toplevel)"
TAG="depth-$(date -u +%Y%m%d-%H%M%S)"
"$DB" test-nvr --src "$SRC" --gpu --require-nvidia --dxvk
"$DB" verify "$ID" --command test-nvr --src "$SRC"
"$DB" build-nvr --src "$SRC" --name "$TAG" --dxvk
"$DB" verify "$ID" --command build-nvr --src "$SRC" --build "$TAG"
```

The staging digest covers the renderer DLL. The optimizer defaults to
off and requires the unmodified Steam image. Enable the depth-copy fix
only in a dedicated test. Use `--opt NIER_FSR_MENU=0` to avoid changing
the private EXE. The companion's optional `--cpu-slices` redirects two
calls inside checked instructions. A resulting `site_mismatch` is a valid
refusal and cannot establish activation.

When one NVR arm specifies the depth flag, the other NVR arm defaults
to an explicit off control. Both use the unmodified image and must report
host status. For a native comparison on the same renderer build, use a
separate non-strict run for Forest Kingdom. See [scene quality](scene-quality.md).

```bash
"$DB" abba --a "$TAG" --b "$TAG" --blocks 1 --locations amusement_park,city_ruins_center,flooded_city,desert_center,abandoned_factory \
  --hold-enemies --strict-scene --motion still,orbit360 --seconds 6 --warmup 15 \
  --profile-draws --capture-once --orbit-check --opt NIER_FSR_MENU=0 --opt NIER_FSR=off \
  --opt-a NVR_OPT_DEPTH_COPY=0 --opt-b NVR_OPT_DEPTH_COPY=1
"$DB" verify "$ID" --command abba --src "$SRC" --build "$TAG"  # A
"$DB" verify "$ID" --command abba --src "$SRC" --build "$TAG"  # B
"$DB" compare --strict --json "$OUT/summary.json"
"$DB" verify "$ID" --command compare
```

With an explicit `NIER_FSR_MENU=0` and `NIER_FSR=quality`, Linux stages
1712×960 and AA off in the disposable prefix. The in-game menu normally
selects those settings. A profiled run requires a matching 1/1/1 scene
draw at that extent in every burst. Check `sample_coverage.activation`.
The v3.3 Quality comparison uses `NIER_TEMPORAL=fast`.

## Check actual execution

Read `engine_host` by session ID. An explicit off control must show the
validated image and inactive feature. An on arm must also show the
request, an enabled feature and one active patch. `depth_copy` binds
samples to the PID of that session. The diagnostic requires copy 1 and
consecutive multiples of 256 with nondecreasing timestamps and no
reported failures. Compare source and destination counts after both
releases. The return value of Release is diagnostic only. This series
cannot count unsampled final calls, other objects, memory used by private
driver references or all events at shutdown.

For a soak, use a dedicated `sweep --profile-only --profile-draws` with
`--warmup 610`. Verify that the first and last copy timestamps actually
span at least 600,000 ms. Check the original destructor and reset paths
independently. Use a separate live `vvl` per renderer configuration and
inspect `vvl_activation`, `vvl_errors` and `vvl_examples`. Successful
execution of the command alone does not establish clean validation.

## Stock and Mac FX

The optional DevBench stock adapter forwards the game's single D3D11
import to the system D3D11 module. No companion API is used by the
optimizer. Build the DevBench helper with `engine/build.sh`. Stage a
copy of the verified `bridge/bin/nier_engine_opt.dll` in the DevBench
`engine/` directory on Oasis. For macOS, place the verified optimizer
and the DevBench-built `stock.dll` in `build/linux-arm64/engine/`
alongside the normal guest bundle. Keep all binaries private.

Supply `--opt NIER_ENGINE_HOST_SHA256=<sha256>` on both stock arms,
with the exact SHA-256 of that DLL and an explicit depth option on each.
The adapter is common to both arms. Omit both options to run unmodified
stock. The runner checks both copies and records the adapter digest.
Neither Steam's D3D11 nor Proton's system DLL is replaced. Use
`--command fx --build stock` for both verifications of a Mac comparison.
A stock FX engine comparison can stage the same `--fx-ao on` settings
in each private prefix. The [FX limitations](fx-steamos.md) still apply.

## CPU work and camera coverage

Build `engine/samples` with the DevBench helper build on Linux. Request
`sweep --profile-only --engine-samples --seconds 10` without CPU redirects.
The separate guarded window counts user-mode thread CPU samples at
100,003 ns intervals on threads present at the start. Only fixed Steam
code ranges and totals enter the summary. A lost, throttled or empty
recording is rejected. Inspect `engine_sample_guards` separately from
the per-view GPU bursts. Counts estimate time spent in the listed
instructions and omit callees outside them, including the driver. Shared
hash and intern routines serve many callers. Zero samples cannot prove
that a path never executed.

Add `--orbit-check` with a 4–60 second live `orbit360` motion. The extra
revolution occurs outside the timed interval. Nine committed positions
must retain target, radius and height, advance both counters, move in
the expected direction with bounded angular steps and return near the
start. Review `orbits` for the actual offsets. These samples check camera
motion. They cannot rule out a one-frame image artifact. The normal
A/B/B/A PNGs remain still views, even on rows labelled with a motion.

## Count the submitted work

Run this on a verified saved summary, including an exported FX summary.
Verify the new receipt as well as both arms of the original run.

```bash
"$DB" analyze submissions "$OUT/summary.json" --bucket R09
"$DB" verify "$ID" --command analyze
```

The report groups the profiler's pipeline rows by pass in each visit.
It preserves the input digest, tag, frame count and timing mode. A shader
hotlist can include both stages of the same draw. Summing that list can
double count work. Compare index and draw totals per frame before using
the pass timings. FX tile execution is particularly sensitive to inserting
a timestamp around every draw. Keep `profile_draws` modes separate.

## Inspect validation beyond the examples

Use the verified session ID to select the corresponding saved log directory.
Keep the logs private. Check the activation list and match the original
`vvl_errors` count against `matching_lines`.

```bash
"$DB" analyze validation "$HOME/.local/state/nier-devbench/runs/$SESSION/logs"
"$DB" verify "$ID" --command analyze
```

This binds the available validation, Proton and game logs. It counts every
VUID and synchronization hazard token, including repeats in specification
references. One diagnostic can span several lines. Inspect unmatched lines
and compare the complete identifier sets against a clean control. Empty
counts alone cannot establish that the layer ran.
