# Restart a local benchmark queue

Use `queue` for several comparisons or for a comparison that needs more than
one balanced block. It runs in the foreground on this machine, one job at a
time, in file order. Each block runs a separate `abba --blocks 1 --max-sessions 4`
with four independent sessions. The first failure stops the queue.

## Plan and preview

Save this example as `plan.json`. Replace `candidate` with the name of a staged
DevBench build before running it.

```json
{
  "version": 1,
  "max_sessions": 12,
  "jobs": [
    {
      "a": "stock",
      "b": "candidate",
      "locations": "abandoned_factory,flooded_city",
      "motion": "still,orbit360",
      "seconds": 6,
      "warmup": 12,
      "blocks": 2,
      "profile": true,
      "capture_once": true
    },
    {
      "a": "candidate",
      "b": "candidate",
      "locations": "abandoned_factory",
      "opt_a": ["NIER_FSR=native-aa"],
      "opt_b": ["NIER_FSR=quality"]
    }
  ]
}
```

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
"$DB" queue --name factory-check --plan plan.json --dry-run
```

The preview checks all jobs and prints session and workload counts. It skips
candidate verification and leaves Steam, the benchmark lock, queue state and
evidence untouched. This example schedules three blocks and 12 sessions.
Startup retries use the normal [bounded retry policy](benchmark-retries.md).

- Use a regular JSON file up to 64 KiB with `version` 1, a required
  `max_sessions` budget and a nonempty `jobs` array. The queue accepts at most
  64 blocks in total. Every block costs four planned sessions.
- Each job requires build names `a` and `b` and a `locations` string containing
  `all` or comma-separated verified IDs. Use `stock`, `live-v31` or names from
  `build-nvr`. Queue and build names start with an ASCII letter or digit and
  contain at most 96 letters, digits, dots, underscores or hyphens.
- Defaults are one block, `motion` set to `still`, 10 seconds per timing window,
  15 seconds of warm-up and `stabilize` enabled. Use a comma-separated motion
  list. Duplicate locations or motions would reuse capture names and are rejected.
- `opt`, `opt_a` and `opt_b` are arrays of `NIER_KEY=value` strings. Arm settings
  override common ones. The booleans `profile`, `profile_draws`, `capture` and
  `capture_once` default to false. Draw profiling enables profiling. Choose
  either capture per motion or one still per visit.
- The [scene controls](scene-quality.md) `hold_enemies` and `strict_scene` are
  independent booleans. Both default to false. A strict job still excludes
  catalog combat risks when enemy behavior is held.
- The parser rejects unknown fields. Jobs cannot supply shell commands,
  arbitrary arguments, output paths or Steam lifetime controls.

## Start and resume

Choose a fresh queue name. This command launches the benchmark.

```bash
"$DB" queue --name factory-check --plan plan.json
```

The worker holds the exclusive benchmark lock throughout the queue, including
between blocks. Each block repeats preflight and uses the ordinary timing
guards, cleanup, protected-file checks and evidence writer. A busy lock stops
the worker before it creates queue state.

DevBench writes the first checkpoint in a private staging directory and
renames it to the queue name before launching a session. If the first write
fails, fix the storage problem and start again with the same name. If the
queue already has a journal, use `--resume`.

After an interruption, check `"$DB" session status`. If an interrupted session
still owns the prefix, use `"$DB" session stop` and resolve any cleanup or
integrity error. Then run the same plan with `--resume`.

```bash
"$DB" queue --name factory-check --plan plan.json --resume
```

On resume the worker compares the parsed plan, including job order and budget,
and checks the measurement inputs. Journal version 2 records the SHA-256 of
the running DevBench executable in `.state.devbench_sha256`. Resume requires
identical executable bytes, even if a rebuild kept the same version number.
Version 1 journals lack that digest, so this release requires a fresh queue
name for those plans. The plan format remains version 1 and existing block
receipts can still be verified.

Other inputs include the location catalog, game executable, save contents,
High preset, profiler, companion, staged build receipts and their tree digests,
and the copied runtime files for `live-v31` when used. A changed input, invalid
checkpoint or missing or altered sealed artifact stops the queue before any
new session. Use a fresh name for changed inputs. Keep machine conditions and
driver settings consistent across runs.

## Inspect the results

The command prints the path to `journal.json` in the queue directory. The
journal stores a checksummed, ordered list of completed blocks in
`.state.sealed`. Each entry names an attempt directory and an independent
`abba` evidence ID. Inspect the first completed block with these commands.

```bash
dir="$HOME/.local/state/nier-devbench/queues/factory-check"
jq '.state.sealed' "$dir/journal.json"
id=$(jq -er '.state.sealed[0].evidence' "$dir/journal.json")
"$DB" verify "$id" --command abba --build candidate
attempt=$(jq -er '.state.sealed[0].attempt' "$dir/journal.json")
"$DB" compare "$dir/$attempt/summary.json"
```

A block is sealed only after all four sessions finish cleanup, all planned
windows and guard results are present, timing windows stay within their
session in order without overlap, and DevBench verifies the receipt,
both arms, arguments, summary and requested captures. Profiles are embedded
in the summary. Session logs stay in the normal run directories.

Each seal replaces the journal atomically. If the second block fails, the
first keeps its original directory and evidence. Resume rechecks every seal,
then starts the second block from its first A in a fresh directory. Even an
attempt that wrote a summary just before interruption is ignored until sealed.
Partial attempts remain for diagnosis. A completed queue can be resumed to
recheck its evidence without launching any sessions. Compare each block
separately. The queue never merges timings across attempts.

If a block fails and DevBench cannot save its failure receipt, the CLI
reports both errors. Fix the storage problem before resuming. A block
without a verified receipt always runs again from its first A.
