# Checking sample shading and draw activation

Use a short in-game profile from the location and build under test. Choose
the layout and any shader or size requirement before evaluating the candidate.
A launch setting, a title-screen counter or an error-free log cannot establish
that the draw ran in the burst.

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
"$DB" analyze profile "$BURST"
"$DB" analyze profile "$BURST" --require-layout 4,4,4
"$DB" analyze profile "$BURST" --require-layout 8,8,8
"$DB" analyze profile "$BURST" --require-layout 4,1,8
```

These are independent checks. Set `BURST` to a saved burst stem, its
`.done` or `.meta.json` path, or supply a directory with `--tag NAME`.
The first command reports the evidence without enforcing a target.
Run the check for the layout you expect. Values are **raster, first color,
depth** in that order. Raster counts are powers of two from 1 through 64.
A zero on an attachment axis matches a recorded zero exactly. It means the
layer had no sample count for that attachment, which can mean absent or
untracked. It does not prove that the attachment was absent.

To test a change such as rendering a particular effect at half resolution,
require the expected fragment shader and first color image dimensions on
the same draw. For example, for a 1280 × 720 single-sampled image with a
recorded single-sampled depth attachment, use the expected full fragment
shader SHA-256 from the candidate in `FS_SHA`.

```bash
"$DB" analyze profile "$BURST" --require-layout 1,1,1 \
    --require-fs "$FS_SHA" --require-color-extent 1280,720
```

A required check exits nonzero for invalid timing, inconsistent evidence,
or zero matching parent draws with a known pipeline. A multisampled target
also requires the burst's sample-shading audit to pass. A single-sampled
target checks activation only. On success, `sample_coverage.activation`
records the target and `matched_draws`. A failure reports the target, match
count and coverage summary. Rerun without the requirement for all rows.
Use the normal `verify ID --command analyze` workflow to check the receipt
and its arguments. Keep validation, performance and visual comparisons
separate from this check.

## Reading the result

`valid` covers the existing timing checks. `sample_shading_ok` is true only
when `sample_coverage.status` is `pass`. The coverage object contains totals
and a `layouts` array with the same counts per exact tuple. A mixed draw
appears in one tuple. The analyzer joins shader uses to in-window parent
render events before aggregating pipelines. Detailed child draw timings,
dispatches and unused pipeline binds add no draws. Indexed draws already
contribute to the parent draw count.

| Field | Meaning |
| --- | --- |
| `observed_draws` | Parent draw count, including single-sampled work |
| `eligible_draws` | Draws with more than one sample on at least one axis |
| `measured_draws` | Eligible draws with enough pipeline and shader data for a verdict, independent of individual draw timing |
| `unknown_draws` | Draws with insufficient evidence, including missing shader uses or indeterminate eligibility |
| `violating_draws` | Measured draws with sample shading enabled, sample-rate SPIR-V, or both, counted once |

A confirmed violation yields `fail`. Otherwise missing evidence, invalid timing
or an inconsistent audit gives `unknown`. Fully observed single-sampled work
and bursts with no draws give `not_applicable`. A `pass` requires eligible
draws with complete evidence and zero violations. Check the denominator
before drawing conclusions about the frequency of a feature. Matching a draw
does not measure its performance or prove an internal shader branch executed.

The layer writes `sample_layouts` to the burst audit. Its original
`draws_8x`, `sample_shading_draws`, `unknown_draws` and `offenders` still refer
only to draws touching 8× on any axis. Analysis preserves the raw `audit`,
reconstructs layout coverage from the CSVs even for older captures, and
checks the available audit counters against that reconstruction. Old zero
8× counters cannot certify a 4× workload. Incomplete exports may need a new
capture. The recorded layout covers pipeline raster state, the first color
view and the depth view available to the layer.

### Dynamic raster sample counts

The profiler reads the sample count at draw time. A static pipeline supplies
its own count. For `VK_DYNAMIC_STATE_RASTERIZATION_SAMPLES_EXT`, the layer
tracks `vkCmdSetRasterizationSamplesEXT` on each command buffer, including
commands recorded before a burst. DXVK can leave a zero in both fragment
libraries when the state is dynamic. The layer carries the declaration
through [graphics pipeline library links](https://docs.vulkan.org/refpages/latest/refpages/source/VkGraphicsPipelineLibraryCreateInfoEXT.html)
and ignores the placeholder, even when it is nonzero. On an executable
link the [Vulkan subset rules](https://docs.vulkan.org/refpages/latest/refpages/source/VkGraphicsPipelineLibraryCreateInfoEXT.html)
distinguish an explicit inline fragment subset from a link with no
inline state. With a nonempty library list and no subset declaration,
the layer ignores both inline sample pointers.

The setter can precede or follow a dynamic bind. A static sample-count
bind, secondary command execution, a reset or a new recording invalidates
the previous value. See the [Vulkan dynamic state rules](https://docs.vulkan.org/spec/latest/chapters/pipelines.html#pipelines-dynamic-state).
Missing library records, missing setters and invalid sample counts leave
`raster_samples` at zero. Attachment counts cannot establish a raster count.

In `shaders.csv`, each effective count for a dynamic pipeline has a distinct
`pipeline` ID. Parent totals and timed child draws share that ID, including
when a later draw switches back to the same count. The frame log still
counts Vulkan pipeline creations. The audit counts each parent draw once.
The [historical Desert Center bursts](phase0-baseline.md#sampling-and-limits)
retain their two unknown R26 counts. In a [fresh native 8× capture](phase0-followup.md#native-8-msaa)
the layer resolved both draws as sample-shaded. The original renderer
failed with 26 violations, including 24 R32 cutouts. The corrected
renderer passed the same strict check without any unknown counts.

For an offline regression test, run `./tests/vulkan-samples.sh` with C++20
and Vulkan headers. It uses a fake loader and driver to check library links,
setter forwarding, timestamp order and published rows without a GPU. On
Linux x86-64, build the shared layer first with `./layers/build.sh`. On
macOS the test builds a native Blood archive with test substitutes for
the Linux registry, idle lookup and atomic imports.

## Validation logs

The `vvl` summary reports `vvl_log_status`. Missing, empty or whitespace-only
game, Proton and private validation logs yield `no_log_data` and omit `vvl_errors`. With usable
text, `diagnostics` or `no_diagnostics` accompanies the count of lines
containing `Validation Error`, `VUID-` or `SYNC-HAZARD`. A count of zero means
the scan found no matches. It does not establish that the validation layer
or synchronization validation was active. The runner requests informational
output in the session's `validation.log`. Check `vvl_activation` for the
layer's startup report and the list of enabled checks. Recent layers print
`- Core Checks` and `- Synchronization` under `Current Validation Enabled`.
Older layers report `Current Enables`. A settings warning or an entry in
the disabled list cannot confirm activation. When the enabled checks are
absent, treat activation as unconfirmed.

`vvl_examples` keeps up to eight matching lines of at most 4096 bytes each.
Longer lines still count toward `vvl_errors`. Add `--profile-draws` to
record a 24-frame draw profile after each validation window. The phase
timings report profiling and analysis separately. See [shader diagnostics](../README.md#shader-diagnostics)
for opt-in particle counters and SPIR-V capture.
