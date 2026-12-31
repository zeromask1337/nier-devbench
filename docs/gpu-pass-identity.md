# GPU pass attribution across Oasis and FX

An analyzed profile can include `dxbc_by_spirv`. Look up the full SPIR-V
SHA-256 from a shader row or pass hotlist. Each value gives `stage`, `archive`,
`name` and the SHA-256 of the entire original DXBC object in `sha256`.
The DXBC header checksum is a separate identifier. Group by source digest
to compare programs across backends. DevBench keeps each observed module
and its timings separate, including programs below the hotlist cutoff.

The [identity table](../src/shader_identity.blood) covers 16 module hashes
for 12 objects in `data000.cpk`. For example, Oasis `2ffe48ef…` and FX
`693036b9…` both identify `shader.dat/SelectCubeTex.cso` at C2. The table
combines the game's shader bindings, renderer input hashes and stock FX
draw and dispatch order. Only an exact module and stage match can supply
a source name. Older prefix hints and pass geometry still aid classification.
None of these aliases enable a renderer replacement or count as matcher
coverage.

## Shared and optional draws

- Active FX sprite shaders `18183b5e…` and `c107fcc7…` identify single-sample
  post-lighting effects. The R27 quad retains its own time. The sprites
  lack a confirmed DXBC name.
- Bloom at game RVA `0x1863E0` has 15 graphics draws. The first downsample
  also occurs in motion blur, so it needs the adjacent Bloom filter in the
  same frame. Exposure at `0x77FC10` adds three downsamples. Its compute
  work stays separate.
- SAO at `0x787710` can skip rendering. Its half-size R32F lead needs the
  known main shader or the complete sequence of three half-size R8 draws
  and a scene-size R8 upsample. Missing passes receive no synthetic time.
- Skin uses a mask followed by two horizontal, vertical and copy sequences.
  The mask has ambiguous source names. The copy shader also appears in
  Bloom and presentation, so its pass depends on context.

## Ambient occlusion

In the [pinned game](re-offsets.md), `0x7CC513` reads the AO dword at
`0x14222C8` (file offset `0x30` in the 72-byte system settings).
`0x79600B`–`0x79602A` update bit 19 of `0x1029B24`, which SAO tests at
`0x7877DE`. Other game conditions can also force this pass. The setting
alone cannot confirm that rendering occurred.

The game registers `SaoCopyZ` at `0x772335` into the binding at
`0x179D000`. SAO selects it at `0x7878BB` and draws at `0x7878F5`,
before the optional Hi-Z mip loop. The 1× half-size R32F draw with
fragment module `7d36af4a…` precedes `SaoMain` (`ec66121b…`), two
`SaoBlur` draws (`1a8b62f7…`) and `SaoUpsampling` (`31c2b4b6…`) in
all 72 [FX sequences](phase0-live.md#fx-ambient-occlusion). All four
modules disappear in the off control. This identifies the first module
with `shader.dat/saocopyz.pso`. Pass classification still requires the
adjacent chain for the depth copy.

New profiles preserve the event ID, dimensions, Vulkan format, sample
count and full fragment hash of each single-draw AO scope with a known
module hash in `per_frame[].ao_draws`. Empty lists are omitted. Earlier FX
exports lack these per-draw dimensions. The [regression tests](../src/profiler_tests.blood)
use synthetic events with observed hashes. Historical summaries retain
their original labels.
