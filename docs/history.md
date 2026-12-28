# Search local test and benchmark history

`devbench history` reads the existing evidence directory on each query. A
completed command becomes searchable as soon as its receipt is saved. There
is no import step, background service or persistent secondary index. History
and verification queries do not issue receipts. A preview or an interruption
before the receipt was written will have no entry.

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
"$DB" history --command test-nvr --config gpu=true --config dxvk=true
"$DB" history --status failed
"$DB" history --status unverified
"$DB" history --build trial --command abba --config NIER_AO=on --scene park
"$DB" history --command sweep --scene park --motion orbit360 --json
```

The example build, setting and scene are illustrative. Filters are exact and
case-sensitive. Repeat `--config KEY=VALUE` to require multiple settings on one
arm. A scene and motion must occur in the same recorded window. The build
filter accepts a stage name, `stock` or `live-v31`. Use the top-level verb for
`--command`, including `analyze` for its subcommands. With no matches the JSON
result is `[]`.

## Read a result

* `verified` means the recorded command exited successfully and passed the
  same historical integrity checks as `verify`, including current stage
  bindings. It says nothing about a particular feature activating, validation
  coverage, or the state of today's source checkout.
* `failed` means a nonzero exit with intact receipt, output and stage links.
  Follow the output path to the recorded error. Failed attempts have no
  measured windows and cannot establish a baseline.
* `unverified` covers damaged or unsupported receipts, missing or changed
  outputs, artifacts or builds, and inconsistent summaries. The entry gives
  the evidence paths and reason. The command filter still works when the
  receipt digest and arguments are intact. Use `history --status unverified`
  alone to include receipts with unreadable metadata.

`--json` returns an array ordered by completion time, newest first, then
by evidence ID. Unverified entries come last. Each entry carries the evidence
ID, local receipt and output paths, status and reason. For intact records,
`record` contains the original arguments, times, exit code, source snapshot
when present, and a map of artifact paths to SHA-256 digests. Source snapshots
include the revision, local changes and source tree digest. These are unsigned
local integrity records. Review paths and arguments before sharing an export.

`arms` contains the matching builds and requested settings. For staged
benchmarks, follow `stage_evidence` to the build receipt and use
`stage_sha256` and `stage_source` to distinguish the runtime and source trees.
Shared options are applied before arm overrides, using the benchmark planner.
The same build can appear on both arms. The settings describe the request.
They cannot confirm the observed game state. Test configurations include
`gpu`, `dxvk` and `no_ccache`. Inspect the original arguments for cache names
and other flags.

Each measured window includes its session, tag, scene, motion and timing
statistics. The receipt binds the summary. A `capture_reference` in that
summary is a relative filename for review. Its bytes and other files missing
from `record.artifacts` have no integrity guarantee from this command.
History accepts a bound summary alongside its referenced capture files
and rechecks every bound file, including those from queued blocks.

## Interpret the FPS change

For a successful staged sweep with explicit renderer settings and an explicit
scene list, history finds the latest eligible sweep that finished **before**
this one started. It searches before applying display filters so a build
filter can still show a change from a different build. The ordered scene
and motion grid, renderer option values, requested duration, warm-up,
profiling, capture, stabilization and Steam settings must match. Each
scenario needs one window, complete timing guards and the requested
instrumentation. Build identity and output directory may differ.
Flagged scenes, partial scene observations and diagnostic-only sweeps
cannot supply FPS baselines. History keeps runs with confirmed observations
separate from older runs with no observations.

Each matched window's `baseline` identifies the earlier receipt, build,
runtime digest and FPS. Its `delta_pct` is
`100 × (current FPS / previous FPS − 1)`. For example, 90 FPS after 100 FPS
gives −10%. A null baseline means no comparison is available. See
`baseline_note` for exclusions on sweeps.

History keeps A/B/B/A sessions separate and never uses them, discovery,
validation, an unstaged runtime, an empty option set or `--locations all`
as a sweep baseline. A historical catalog expansion cannot be reconstructed
from the current catalog. These deltas help investigate regressions. A single
window cannot establish statistical significance. Version 1 receipts also
lack a catalog revision and a complete machine and
game settings fingerprint. Check the original evidence and use controlled
repeat runs before making a release decision.
