# Preventing and diagnosing benchmark retries

## Plan before launch

Use `--dry-run` with `sweep`, `abba`, `discover` or `vvl` to check the selected
locations and count the work. A preview skips source and build verification,
writes no run or evidence files, and never starts Steam. The duration fields
cover requested measurement and warm-up time. Allow additional time for
launches, warps, gate checks, profile bursts, captures and retries.

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
"$DB" abba --a stock --b live-v31 --blocks 1 --max-sessions 4 \
  --locations abandoned_factory,flooded_city --motion still,orbit360 \
  --seconds 6 --warmup 12 --profile --capture-once --dry-run
```

One block runs A/B/B/A. This plan has four sessions, eight location visits,
16 timing windows, 16 profile bursts and eight captures. `--capture-once` takes
a still after the first motion at each visit. `--capture` takes one per motion.
`--pairs` and `--blocks` name the same option and default to two blocks. The
session limit applies to planned sessions before startup retries. DevBench
rejects an oversized plan before hashing the staged builds.

Timed runs take the exclusive benchmark lock before checking active compilers
and persistent GPU competitors. A preflight failure leaves the requested
output directory untouched. Wait for competing work to finish before retrying.
The lock stays held through Steam and game startup, warps, warm-up, timing,
profiling, captures and teardown, including between sessions and repeats.
It is released when the run finishes or fails. VVL skips the lock and timing guard.

## Inspect a rejected window

The CLI reports the last attempt's blocking sample and the path to the complete
diagnostic record. Each failed timing or profile gate writes its own JSON file
in the session's profiler directory. It survives session teardown. If that
write fails, the CLI includes the record in the error message. A rejected
window cannot serve as evidence of a successful run.

1. Read the reported reason and process first. Keep the failed session for
   diagnosis. A warm GPU can still be busy with another process.
2. For a compiler or another GPU workload, let the job finish or coordinate
   with its owner before relaunching. For clock or desktop activity, check
   the last attempt and its history. DevBench has already applied its bounded
   retries. Avoid an outer loop that blindly restarts the entire command.
3. If more context is needed, inspect the failed samples in the saved file.
   Set `evidence` to the reported diagnostic path. This query keeps successful
   samples out of terminal logs.

   ```bash
   jq -c '.attempts[] | (.pre.history[]?, .samples[]?, .post)
          | select(.ok == false) | {reasons,compilers,competitors,retryable}' "$evidence"
   ```

4. Give a retry a new output directory. For a comparison that lost a window,
   repeat the balanced block under the intended conditions. Keep the rejected
   timings out of comparisons. Check `"$DB" session status` after an
   interruption and use `"$DB" session stop` if needed. Leave the session
   record in place for cleanup and integrity verification.

For planned multi-block comparisons, use the [local benchmark queue](benchmark-queue.md)
to keep verified blocks and restart the entire interrupted block in a fresh directory.
