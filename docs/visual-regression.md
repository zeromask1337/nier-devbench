# Visual regression with saved PNGs

Use `visual-regression` to check a candidate against repeated captures from a
known-good build. Keep the historical manifest and its PNGs together. A fresh
candidate needs only its own manifest and images. For a single before/after
pair, use `diff` to see the raw RGB metrics, strip and magnified crops.

## Prepare a comparable set

Choose a scenario ID that identifies the view, camera path, settings and
revision of the capture procedure. Keep the baseline visits independent.
For a still, use one phase such as `"still"` and one frame per visit. DevBench
sweep and A/B/B/A screenshots reset the camera to still even when the timing
row names a motion. Use the row's `capture` filename and the actual pose.
An orbit label alone cannot establish motion coverage. Verify the source
receipts before building manifests. Current Linux NVIDIA and FX sweep and
A/B/B/A capture receipts bind the PNGs alongside the summary. Older Linux
receipts may bind only the summary, so check the artifact list.

For a short sequence, use PNGs captured at known matching camera phases and
intervals. For example, save this as `history/baseline.json` alongside the
files from two visits.

```json
{
  "scenario": "shore-pan-v1",
  "phases": ["start", "middle", "end"],
  "regions": [
    {"name": "waterline", "x": 400, "y": 600, "width": 800, "height": 80}
  ],
  "repeats": [
    {"id": "good-1", "frames": [
      {"phase": "start",  "png": "a1-start.png"},
      {"phase": "middle", "png": "a1-middle.png"},
      {"phase": "end",    "png": "a1-end.png"}
    ]},
    {"id": "good-2", "frames": [
      {"phase": "start",  "png": "a2-start.png"},
      {"phase": "middle", "png": "a2-middle.png"},
      {"phase": "end",    "png": "a2-end.png"}
    ]}
  ]
}
```

Save the candidate manifest as `new/candidate.json`. Additional candidate
visits go in the same `repeats` array. DevBench checks each independently.

```json
{
  "scenario": "shore-pan-v1",
  "repeats": [
    {"id": "trial-1", "frames": [
      {"phase": "start",  "png": "b-start.png"},
      {"phase": "middle", "png": "b-middle.png"},
      {"phase": "end",    "png": "b-end.png"}
    ]}
  ]
}
```

* Paths are relative to the containing manifest or absolute. Each frame
  must be a distinct regular PNG file. Reusing the same file through a hard
  link also fails. Independent images with identical bytes are valid.
* The baseline needs at least two visits, the candidate at least one.
  Visit IDs must be unique within each side. Both sides need the same
  nonempty scenario and exactly the listed phases in order, once per visit.
  Every image must have the same width and height. DevBench trusts the
  declared camera phases and cannot detect mislabeled images or verify poses.
* The full image is always checked. Optional `regions` add named rectangles
  to every check so a small local regression cannot disappear in a frame
  average. Coordinates are zero-based from the top left. Rectangles must be
  nonempty and fit inside the image. Region names must be unique. `full` is
  reserved.

## Run and gate

```bash
./bin/devbench visual-regression history/baseline.json new/candidate.json \
  --temporal --tolerance 2 --max-changed-pct 0.1 --max-variable-pct 20 \
  --out runs/shore-trial-1
```

Omit `--temporal` for stills or unrelated phases. Use a new output directory
for each invocation. DevBench prints the JSON report and writes the same
report to `regression.json` with one full-resolution heatmap per check.
Missing, corrupt, incomplete or misaligned inputs are command errors. They
return a nonzero status and publish no partial report.

A completed comparison exits zero for all three visual verdicts so its
evidence remains verifiable. For automation, require command success and
a `pass` verdict. This example uses Bash and `jq`.

```bash
set -eo pipefail
./bin/devbench visual-regression history/baseline.json new/candidate.json \
  --temporal --out runs/shore-ci-1 | jq -e '.verdict == "pass"'
```

Verify a completed command with `./bin/devbench verify "$ID" --command visual-regression`
using the evidence ID printed on stderr. The receipt binds the two manifests,
every input PNG, the report and every heatmap. Keep those files in place for
verification. The report includes the SHA-256 digests of the exact input
bytes, visit IDs, phases, paths, dimensions and effective limits.

## Read the result

For each pixel at each phase, DevBench finds the minimum and maximum of
each RGB channel across all baseline visits. Alpha is ignored. The widest
channel range is the **baseline span**. The largest distance of a candidate
channel outside its own range is the **excess**. With baseline red values
of 10 and 18, a candidate value of 15 has zero excess, 20 has excess 2,
and 21 has excess 3. Movement in red cannot excuse a change in blue.

The optional temporal check uses the same calculation on **signed**
channel changes between consecutive frames of each visit. Two baselines
that hold steady at 100 and 110 can admit a candidate of 100, 110, 100 in
each still. Its transitions of +10 and −10 stand out against two steady
baselines. This flags transitions for flicker or ghosting review. It cannot
diagnose the cause or assess frames between captures.

| Option | Default | Meaning |
| --- | ---: | --- |
| `--tolerance` | 2 | Integer from 0 to 255. A span above it counts as variable. An excess above it counts as changed. |
| `--max-variable-pct` | 20 | A region above this percentage of variable pixels is inconclusive. |
| `--max-changed-pct` | 0.1 | A region with acceptable baseline variation fails above this percentage of changed pixels. |

Both percentages range from 0 to 100. Equality is allowed at every limit.
Each region uses its own pixel count as the denominator, including moving
pixels. Set limits using independent same-build runs before evaluating a
candidate. A wide historical range can hide changes within it. Recheck
unreliable views with better synchronized captures.

The overall verdict is `fail` if any region fails. Otherwise any inconclusive
region gives `inconclusive`, and the rest pass. The top-level counts
`passed`, `failed` and `inconclusive` count region decisions across all
visits, phases and transitions. In `checks[]`, `from_phase` identifies the
start of a temporal step and is null for a still. Each region reports
variable and changed counts and percentages, peak baseline span, mean and
peak excess, and the first peak's absolute pixel coordinates when positive.

Open the check's `heatmap` alongside the input images. Blue shows baseline
span, red shows candidate excess, and purple shows both. Each intensity is
multiplied by eight and capped at 255. The map includes subthreshold values
so small changes and moving effects stay visible. Use the numeric report
for exact distances.
