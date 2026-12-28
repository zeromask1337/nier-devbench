# Find a missed frame budget

Use the saved profiler directory for one session. To inspect a benchmark,
pick the tag from a row in `summary.json` and use the profiler directory
from the same session. A sweep or ABBA run can span multiple sessions.

```sh
devbench analyze timeline saved/prof --summary saved/summary.json \
  --tag 00_park_orbit360 --trace slow.trace.json
```

Open the new file in [Perfetto](https://ui.perfetto.dev/). The command runs
offline and prints JSON to stdout. Omit `--trace` to inspect the JSON alone.
The exporter refuses to overwrite an existing file.

For a continuous presentation log alone, use the directory containing
`frames-PID.csv`. Supply `--pid` if it contains several logs. This mode scans
all complete presents, including setup, loading and any diagnostic frames.
Use the summary and tag for conclusions about a measured FPS window.
Supplying just `--tag` adds a completed diagnostic burst to the continuous
view. Guard observations require the summary.

```sh
devbench analyze timeline saved/prof --pid 123 --fps 60 --before 12 --after 24
```

## Read the result

- The target defaults to 120 FPS. An interval misses when its recorded
  `dt_ms` is strictly greater than `1000 / fps`. The first present supplies
  a time anchor. Its interval crosses the start boundary and is excluded.
- `frames.intervals`, `misses` and `longest_streak` count intervals over the
  whole selection. Each uninterrupted streak of misses forms one cluster.
  `worst_cluster` has the greatest sum of milliseconds over budget. It
  reports both endpoint frame IDs, the peak and the total overrun. The
  longest streak's endpoints and the slowest individual frame are also
  reported, since each can occur in a different cluster.
- `frames.history` surrounds `focus_frame`, the slowest interval in that
  cluster. Ties favor the earliest occurrence. With no misses,
  `worst_cluster` is null and the slowest in-budget interval is selected.
  The default is 30 intervals on each side, clipped at the selected
  boundaries. Each side accepts 0 through 600.
- `window` describes the selected summary row. When present,
  `window_cpu_ms` is the recorded process total for that whole window.
  The saved data cannot assign thread CPU time to individual frames.

## Read the trace

The [Chrome JSON trace](https://perfetto.dev/docs/getting-started/other-formats#chrome-json-format)
uses microseconds and synthetic track IDs. The host tracks share a
monotonic clock. The earliest retained host timestamp is displayed at
zero. Original nanosecond timestamps remain in event arguments.

- **Frame intervals** end at the entry to the named frame's present call.
  A **host present** slice starts at that entry and shows elapsed time
  inside `vkQueuePresentKHR`. Older logs without `present_ms` omit that
  track. Available draw, dispatch, pass and pipeline counts are arguments.
- **NVML guard polls** are timestamped observations. The command keeps
  samples inside the context and the nearest one on either side within
  the FPS window. Only successful timing attempts for the selected tag
  qualify. Polls from rejected attempts or separate profiling windows
  are excluded. Values between probes are unknown.
- **Diagnostic GPU** operations come from the matching completed
  `TAG.done`, `TAG.meta.json` and `TAG.events.csv`. Passes and nested draws
  have separate tracks. The profiler records this burst in a later camera
  run. Its frame IDs belong to the burst. The offset between Vulkan device
  ticks and the host clock is unknown. The trace places the earliest GPU
  event 1 ms after the last host event for display only. The gap carries
  no timing information. Device offsets use the recorded tick width and
  period, assuming adjacent available starts are less than half a counter
  range apart. Slice durations use `gpu_us`. Unavailable queries are
  counted and skipped. A missing period suppresses GPU slices.

## Bounds and input checks

The scanner keeps a rolling buffer of at most 601 file positions, then
rereads just the chosen context from the same file. It ignores a torn
last frame. Complete rows must have consecutive frame IDs, increasing
`mono_ns` and positive intervals matching their timestamps within 1 µs.
A selected benchmark must also match both saved frame boundaries.

CSV records are limited to 16 KiB. Summary and burst metadata inputs are
limited to 64 MiB and 64 KiB respectively. The reader visits JSON fields
without loading the shader lists as objects. It keeps up to 256 in-context
polls plus two neighbors and reads at most 4,096 diagnostic event rows
for export. Check `guard_truncated`, `gpu_truncated`, `gpu_unavailable`
and `gpu_status` before interpreting a partial trace.
