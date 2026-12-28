# Screen a variant and account for benchmark time

## Choose the work before launching

For a shader or pass investigation, preview a diagnostic sweep. Set `DB` to
the installed DevBench executable, `TAG` to the staged build and `VIEW` to
a verified catalog location. Use a fresh output directory for each variant.

```bash
"$DB" sweep --build "$TAG" --locations "$VIEW" --motion still,orbit360 \
  --profile-only --profile-draws --warmup 6 --capture-once --dry-run
```

This plan has one launch, two guarded bursts, one still capture and no FPS
windows. Remove `--dry-run` to execute it. `--profile-only` implies
`--profile`. Omit `--profile-draws` for pass-level queries. `--seconds`
still sets the duration of the scripted camera motion. The burst requests
24 frames and does not wait out a separate FPS interval.

The fast path skips one timing gate, pose preparation, FPS sample and log
readback per motion. Launch, reservation, load preflight, warm-up, the full
profile guard and bounded retries, fresh poses, capture and integrity checks
still apply. Each variant starts a fresh game. The time saved depends on the
machine and workload. Use a full sweep with `--profile` to see both costs.
Use `abba` for independent A/B/B/A sessions. Only `sweep` accepts
`--profile-only`.

**Diagnostic output is ineligible for FPS comparison.** Both the preview
and the saved summary carry `profile_only: true` and `fps_comparable: false`.
Read `diagnostics[].profile` and the optional `diagnostics[].capture`.
DevBench requires the matching burst, consecutive successful 1440p presents,
valid queries and the requested draw mode. It leaves `results` empty, so
`compare` rejects the run. There is no measured frame range for counter
attribution. A complete burst alone cannot establish feature activation,
visual quality or an FPS change.

## Compare requested work with elapsed time

`sweep`, `abba`, `discover` and `vvl` embed `phase_timing` in the verified
`summary.json` artifact. The CLI continues to print the summary path.
Verify the command receipt with the matching build before using results.

```bash
"$DB" verify "$ID" --command sweep --build "$TAG"
jq '.phase_timing | {
  requested_fps_s: .plan.measurement_seconds,
  requested_warmup_s: .plan.warmup_seconds,
  actual_s: (.elapsed_ns / 1e9),
  phases_s: (.exclusive_ns | map_values(. / 1e9)),
  reconciled: ((.exclusive_ns | add) == .elapsed_ns)
}' "$SUMMARY"
```

The plan matches `--dry-run` and counts requested work before retries. Timing
starts just before reservation and ends after teardown and any in-memory
analysis, before final summary publication. Initial candidate verification,
argument parsing, final output hashing and receipt I/O lie outside this span.
VVL retains its unguarded path.

- `start_mono_ns` and `end_mono_ns` use the host monotonic clock. Subtract
  them for an inclusive duration. `parent` indexes the enclosing interval
  in `intervals` starting at zero. `nested_ns` counts its direct children.
- **Sum only `exclusive_ns`.** The totals include failed and repeated work.
  `other` covers gaps between top-level intervals. `checkpoint` records the
  cost of publishing progress. Running checkpoints contain only the totals
  for intervals closed so far.
- `setup` includes launch attempts and retry cleanup. Drill into
  `integrity_snapshot`, `workspace`, `steam`, `gamescope`, `game_launch`
  and `boot_and_navigation`. The latter includes title and save navigation.
  `teardown` includes `integrity_verify`. Steam release is separate.
- `collection` includes warp and arrival, pose settling, warm-up and the
  requested windows. `sample` uses the exact boundaries of the FPS interval.
  Published FPS uses the presentation timestamps inside that interval.
  `presentation_readback`, `profile`, `profile_analysis` and `capture`
  run outside it.
- `sample_attempt` and `profile_attempt` give the tag, attempt number and
  outcome. `guard_pre`, `guard_post`, `guard_boundary_join` and the two
  guard backoffs measure elapsed costs on the controlling thread. The
  `monitored` interval has `parallel_probes: true` because workers poll
  alongside the callback. Its elapsed time cannot be treated as additional
  guard cost or used to infer how polling affects frame pacing.

## Interrupted runs

After preflight, DevBench atomically replaces a
`phases-<start_mono_ns>.partial.json` file in the output directory at safe
boundaries. It writes no timing files inside a sample or burst. A hard
interruption leaves the last checkpoint with `status: running`. The optional
`next` field identifies the pending operation. An ordinary failure attempts
to save `status: failed` after cleanup, preserving the original error.
Preflight rejection leaves the output directory untouched.

Success embeds the finished trace in the summary and removes that run's
checkpoint. Partial traces are for diagnosis only. Follow the
[retry guide](benchmark-retries.md) for session cleanup and rejected guard
samples. Repeat a failed comparison with a complete balanced block.
