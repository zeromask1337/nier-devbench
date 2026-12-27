# Blood 0.0.24 performance

The CLI, profiler and Windows companion pin [Blood 0.0.24](https://github.com/anomalyco/blood/releases/tag/v0.0.24).
The CLI also locks `image` to the corresponding release. The build cache
checks the compiler selected by each package, including when a different
version of Blood launches it.

## What changed

- The CLI transfers heap-backed strings into byte buffers with the new
  `std.text.into_bytes`. It reuses that storage across log reads and hands
  formatted JSON to the durable file writer. The log reader keeps a partial
  line between reads, including any split UTF-8 sequence. Its working memory
  depends on the longest line and the 128 KiB read size.
- The new `std.path.is_normalized` replaces path splitting and normalization
  in the absolute path check. The filesystem and symlink checks still run.
- Report generation borrows text and encodes each image in 192 KiB blocks.
  The input file still goes through the existing checked reader. The
  temporary Base64 text stays within 256 KiB even for a large image.
- Image comparisons use eight-pixel SIMD operations for RGB differences and
  vectorized, tiled Lanczos filtering. The filter keeps the original fixed-point
  rounding after each axis and checks its accumulator bounds.
- The profile reader classifies CSV columns once per header, keeps the quoted
  CSV fallback and groups borrowed shader rows by event. The layer caches
  immutable CSV fields for up to 512 pipelines during publication. It still
  audits parent passes and formats uncached rows individually.

## Measured CPU cost

Both columns use 0.0.24 release builds with the same `image` dependency.
The baseline is DevBench `dd26e63` with that dependency updated. This isolates
the source changes from the compiler upgrade. Results are medians on an
Intel Core i5-11400F running Linux x86-64, using synthetic data on tmpfs.
Each comparison included a warm-up and varied the execution order. The
fixtures checked output equivalence, including PNGs, JSON, HTML and burst files.

| Workload | Before, ms | After, ms | CPU saved | Samples per version |
|---|---:|---:|---:|---:|
| Compare two 1440p PNGs, write strip, four crops and JSON | 305.47 | 135.87 | 55.5% | 12 |
| Same PNGs, metrics and JSON only | 38.72 | 24.74 | 36.1% | 12 |
| Load, analyze and serialize a detailed profile | 75.92 | 64.57 | 14.9% | 16 |
| Load, analyze and serialize a pass-only profile | 30.87 | 27.05 | 12.4% | 16 |
| Publish detailed burst, sample shading off | 16.15 | 11.73 | 27.4% | 36 |
| Publish detailed burst, minimum sample shading 0.125 | 20.37 | 12.36 | 39.3% | 36 |
| Publish pass-only burst, sample shading off | 5.68 | 3.72 | 34.6% | 36 |
| Publish pass-only burst, minimum sample shading 0.125 | 8.08 | 4.30 | 46.8% | 36 |
| Count validation errors in a mixed log | 37.70 | 3.98 | 89.5% | 12 |
| Collect counters and emit JSON from the mixed log | 100.79 | 5.70 | 94.3% | 12 |
| Collect counters and emit JSON from 50,000 counter lines | 81.92 | 68.65 | 16.2% | 12 |
| Embed three 5 MiB files in an HTML gallery | 12.87 | 8.27 | 35.7% | 12 |
| Write a prepared 16 MiB JSON string with room for a newline | 9.49 | 3.66 | 61.5% | 12 |

The PNG measurements use process CPU across four workers, including decoding
and output. The frames are successive 2560×1440 FFmpeg `testsrc2` images at
5 Hz. Profile analysis uses child process CPU including startup and JSON.
The other timings use the calling thread's CPU clock. Allocation counts
from `std.perf` measure cumulative work. Peak resident memory was outside
the scope of these runs.

The profiler fixtures use 24 frames, 48 passes per frame, 32 draws per pass
and 128 recurring pipelines. Detailed analysis processes 38,016 events and
73,728 shader rows. The analysis step alone fell from 101,999 allocations
to 6,233. Publication used two extra allocations totaling about 33 KiB per
burst to cache columns. With 36,864 unique pipelines, the measured publication
saving narrowed to 2–7%. Publication timing excludes in-frame recording.

The mixed log has 250,000 mostly unrelated trace lines, counters every
500 lines, validation markers every 997 lines and an unterminated malformed
suffix. The validation scan went from 250,007 allocations to 10. Skipping
irrelevant lines accounts for much of the counter saving. A second trace
where every line contained `NieR.dll` and `reason=2` saved 9.1%.

These are offline DevBench measurements. Game frame rate, GPU cost and
live session behavior were outside the benchmark.
