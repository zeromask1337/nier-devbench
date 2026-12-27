# Qualify a benchmark for release use

Use A/A controls to measure how much a view varies when the renderer and
settings stay the same. Qualify each location and motion before using it
to judge a candidate. A repeatable still view tells you nothing about its
orbit. A qualifying result covers only the grid and configuration in the
JSON report.

## Run offline

Choose the grid, sample count and limits before reviewing the results. Set
`DB` to the DevBench executable. Use the evidence IDs printed by successful
timing commands. Keep their summaries and the staged renderer intact.

```bash
"$DB" analyze qualify --command sweep "$FIRST" "$SECOND" "$THIRD"

"$DB" analyze qualify --command abba --min-repeats 3 \
  --max-fps-spread-pct 3 --max-p99-spread-ms 1 --budget-ms 8.33 \
  --require-scene --strict "$CONTROL" > qualification.json
```

The second example requires at least three complete A/B/B/A blocks with
identical arms. You can supply several A/A receipts to reach that count.
The command uses local evidence and the current location catalog. It
doesn't start a session, read a renderer checkout or need a GPU.

**Use `--strict` to gate promotion.** A valid request writes JSON on stdout,
including on a denied promotion. Without `--strict`, a completed assessment
exits successfully even when `eligible` is false. With `--strict`, any
ineligible scenario causes a nonzero exit. Invalid evidence or an invalid
request always fails. Stop on failure and never reuse an old result.

## Read the decision

The report includes the input IDs, build evidence ID, effective settings,
policy and an ordered `scenarios` array. The top-level `eligible` requires
every scenario to be eligible. Each scenario reports its counts, measured
extremes, spreads, status, reasons, budget outcome and eligibility.

| Status | Meaning |
| --- | --- |
| `stress-only` | The catalog marks the location `combat_free=false`. Keep it in a separate stress suite even when its timings look stable. |
| `inconclusive` | A scene check failed, was unknown, covered only some sessions, or was required and missing. The report retains scene exclusion reasons. |
| `insufficient` | Too few independent repeats met the requested plan. |
| `unreliable` | The FPS or P99 spread exceeds its limit. |
| `reliable` | The scenario meets the repeatability criteria. A requested absolute budget can still block promotion. |

One repeat is one sweep or one complete A/B/B/A block. Four independent
launches in a block contribute four windows per scenario and **one**
repeat. All accepted windows enter the ranges, including slow ones.
Retries, adjacent frames and diagnostic bursts never increase the count.

| Option | Default | Inclusive rule |
| --- | --- | --- |
| `--min-repeats` | 3 | At least this many repeats. The floor is 2. |
| `--max-fps-spread-pct` | 3 | `100 × (max_fps − min_fps) / min_fps` must stay within the limit. |
| `--max-p99-spread-ms` | 1 | The highest minus the lowest window P99 must stay within the limit. |
| `--budget-ms` | Unset | Every window P99 must meet this positive limit when set. `budget_met` is null otherwise. |
| `--require-scene` | Off | Require `scene.comparable=true` on every row. Use this for promotion when observed scene state is required. |

The thresholds are starting points for a repeatability policy. They give
no statistical confidence estimate. The P99s describe individual timing
windows. Computing a pooled percentile or the fraction of frames over
budget would require the original frame intervals.
For older summaries with no scene observations, `scene_checks` is zero.
Such controls can establish timing stability by default. They cannot
establish that a camera, player or enemy state was observed.

## Evidence requirements

The reader checks the command receipt, successful exit, recorded output,
bound summary bytes, build receipt and current staged files. It rejects
raw paths, previews, validation runs, unpinned `stock` and `live-v31`
aliases, changed artifacts and repeated evidence or session IDs.

DevBench reconstructs the plan from each verified command line. Both arms
and all controls must use the same staged build and effective renderer
options, including arm overrides. The ordered grid, duration, warm-up,
stabilization, Steam retention, profile and capture modes must match.
Every session needs the planned windows in order, verified integrity and
successful GPU checks. A partial block or a missing measurement fails the
whole request. No scenario is silently dropped.

Qualification describes repeatability under the recorded settings. It
doesn't establish the effective in-game graphics settings, the historical
catalog version, feature activation, visual correctness or candidate
performance. Keep the report with those separate checks. Verify each
original receipt with `verify ID --command sweep --build TAG` or
`verify ID --command abba --build TAG`. For a successful qualification,
`verify ID --command analyze` checks the saved analysis output.
