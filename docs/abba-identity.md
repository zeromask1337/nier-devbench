# Reading an A/B/B/A comparison

Pass one saved A/B/B/A run to `compare`. Use the run directory or its
`summary.json`. The HTML report reads the same windows from the root summary.

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
"$DB" compare runs/toggle
"$DB" compare runs/toggle --json --strict
"$DB" report runs/toggle
```

Arm A is the baseline. The FPS change is `100 × (B / A − 1)`. For example,
100 FPS with one setting and 120 FPS with another gives +20.00%. Reversing
those settings gives −16.67%. The P99 delta is B minus A in milliseconds.

The readers take option labels from `comparison.label_a` and
`comparison.label_b` and recompute the measurements from `results`. A stale
saved percentage cannot override the windows. Each row's `arm` identifies its
side, including when both settings used the same build. Timing is grouped by
arm, location and motion. FPS is weighted by duration. Repeated windows count
even if they have identical values.

Older summaries can omit the labels or the arm field. DevBench falls back to
build names for display and distinguishes equal names with `(A)` and `(B)`.
For untagged rows with two distinct builds, the first build is A. Otherwise
DevBench infers A/B/B/A from the first appearance of each session, or from
each view's window order if sessions were never recorded. Check the original
command for any option values missing from the summary.

## Checking completeness

By default, comparisons with usable overlap still show measurements. Look for
**Exploratory only** in the terminal or HTML, or `exploratory: true` and the
`issues` list in JSON. Only views found on both sides contribute to the
aggregate. Unpaired views are listed. With no matches, `compare` fails and the
HTML report can still show the available windows.

Use `compare --strict` to exit unsuccessfully before printing a comparison
when any issue is present. Every combination of recorded locations and motions
must cover each A/B/B/A session once, in complete four-session blocks.
A/B/B, duplicate windows, and a view missing an entire block fail this
check. Profiles and captures must be
consistent across windows for each view. Validation-layer runs are unsuitable
for timing comparisons, even with zero validation errors. If the run contains
scene evidence, every timing row must be marked comparable. A flagged run or
incomplete observations produce an exploratory report and fail strict comparison.
Older runs with no observations retain their previous behavior.

For two independent timing runs, use `compare BEFORE AFTER --strict`. Both
sides must cover the same views with equal sample counts and a single build
per side. Compare each A/B/B/A run separately so its arms stay distinct.

These checks use the saved evidence. They cannot establish scene stability,
recover omitted settings or detect a whole run segment missing from every
record. Check the planned workload and verified command before making a
release decision.
