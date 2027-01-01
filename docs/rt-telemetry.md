# D3D11 texture creation and depth copies

The DevBench companion enables four extra sites with `DEVBENCH_CPU_PROFILE=1`.
Both `--cpu-profile` and `--cpu-slices` set it. Ordinary sessions and
`--cpu-log` leave the sites untouched. The tracker needs a CPU log to export
a snapshot. It uses no additional game thread or command.

## Collection and interpretation

After [recording](cpu-profiling.md#record), wait for a successful
`devbench cpu-stop` before reading `rt.json` beside `cpu.csv`. The first
stop creates the file exclusively. A later stop rewrites the same open
file. Each snapshot covers completed calls since installation, including
startup and periods when the CPU row writer was paused. A zero
`setup_calls` means the tracker hasn't seen the initialization routine
return. An asynchronous DLL load can miss early creations.

A `sweep --profile-only --cpu-slices` copies the file into the result
directory. For FX the host copy is in `result/rt.json`. If
`cpu_recording.rt_tracking` is true, the result must have a valid snapshot
of at most 2 MiB. Verification checks the file against both `rt_sha256` in
the summary and the receipt's artifact digest, including the original guest
receipt on FX. Older companions omit the flag and need no extra file.
Changing a snapshot invalidates its evidence.

**Schema 3** adds one record per identified depth resource and probes every
completed copy. The reader also accepts schema 2 (one probe every 64
non-null occurrences per role, no identity) and schema 1
(`observed_refcounts: null`). All versions cover successfully returned
game resources. The tracker cannot count a texture that was created and
discarded inside a failing factory. The totals
are cumulative logical sizes. They exclude driver-specific tiling, pitch,
alignment and residency. Recreating a texture counts again, so these numbers
cannot establish current or peak VRAM use.

- `targets` lists individual textures. Each successful target has a
  `target_id`, a primary and sometimes a separate resolve with the same ID.
  The primary's `target_logical_bytes` and `target_logical_mib` include that
  resolve. A second pointer to the same texture counts once. Names come
  from bounded printable strings in the executable's read-only data.
  Unavailable names are null. Names can repeat, including literal `[i]`.
- `dds` groups returned textures by the complete descriptor. Each
  `count` is the number of creations in that bucket. `logical_bytes` and
  `logical_mib` in either array are per texture.
- The descriptors come from a single read-only `GetDesc` per distinct
  returned texture. Fields include the numeric DXGI format, width, height,
  depth, array size, resolved mip levels, sample count and quality, usage
  and all flags. Dimensions absent from a 1D or 3D descriptor use unit
  extents or counts. Each mip halves the active dimensions with a minimum
  of one. BC formats use whole 4×4 blocks per mip. The sum includes depth
  slices, array layers and samples. Unsupported layouts, including planar
  formats, have null sizes. MiB uses exactly 1,048,576 bytes.
- `totals.targets` and `totals.dds` include `created`, `factory_failures`,
  `unknown_sizes`, `known_logical_bytes` and `known_logical_mib`.
  Byte overflow makes the sum null. There are 1,024 target rows and 1,024
  DDS buckets, with up to 16 probes per DDS lookup. `detail_dropped`
  counts omitted creations. They still contribute to the totals. A
  snapshot copies the DDS table under a lock. All formatting and file I/O
  happen on the IPC worker after releasing it.

## Verified sites and ABI

The stock Steam x64 image has SHA-256
`09854c2d45d9a72e66357e72f50cee379bb2eafe35b3d64e5e88f4eddc8613fa`.
All addresses below are RVAs in hex. Each replacement covers one complete
instruction. Runtime guards check the stock bytes and key surrounding
instructions twice, including after suspending peers. The original
three-byte COM calls and the vtables remain intact.

| Patched site | Original bytes | Win64 behavior |
|---|---|---|
| `7729d4` | `e8 37 16 00 00` | Calls setup at `774010`. Forward ECX, EDX, R8D, R9D and return EAX. |
| `25cfa7` | `e9 d4 c5 ff ff` | Tail jump to `259580` after adjusting RCX. Forward RCX, RDX, R8, R9 and the name at entry RSP+28. Preserve EAX. |
| `25a2af` | `e8 dc 1a 00 00` | DDS factory `25bd90` takes device, output, view output and descriptor in RCX, RDX, R8, R9. Preserve EAX. |
| `2562cd` | `41 ff 92 70 01 00 00` | Inside `256250`, forward all nine arguments once to context slot +170, `CopySubresourceRegion`. |

Setup passes label pointers through the target builders. For example,
`774064 → 248270 → 24ad30 → 253690` forwards the name through stack argument
five to device slot +60. The thunk at `25cfa0` dispatches to `259580`.
`259775` and `2597a7` call device slot +28, `CreateTexture2D`. The other
branch at `2597c0` calls `AddRef`. On success, `259984..25999d` publishes
a pointer at the original RDX+60 with primary and sampling textures at
+0 and +8. The DDS magic check at `259f53` precedes the call to `25bd90`.
The dimension selects `25bfc5` (1D), `25bee1` (2D) or `25be2a` (3D).
Only a return of one publishes a texture through the original RDX.
The companion never retains the objects.

## Depth-copy observations and inference

**Ownership verdict.** The inspected success path loses one public COM
reference for each non-null `GetResource` output. That is two for a normal
copy, even if both views refer to one resource. The copy borrows its inputs.
Neither output escapes to a caller that could release it. This establishes
an ownership bug on this path. Only an observed count series can quantify
growth on a particular texture. An unrelated release through another alias
can offset growth. The profiler leaves the game's ownership unchanged.

### Caller and release audit

The [read-only PE check](../companion/tests/rt_sites.py) follows this path
on the exact image above. None of these additional sites are patched.

1. `7868a7` loads callback `77f350` for registration at `786982` or
   `786a99`. Its conditional branch binds depth handle `10bf9f0` through
   `77f3ff → 243c90`. The latter prepares the surface at binding offset
   `+40` and dispatches at `243d0b` through context slot `+80`. In
   `255df0`, `255f33..255f3b` reads the view through surface `+48 → +8`
   and caches it at context `+80` for `OMSetRenderTargets` at `255fea`.
2. `77f40a → 244140` passes destination handle `10bfa20`. Its wrapper
   dereferences the handle and dispatches at `244167` through
   `Hw::cGraphicContextDx11` vtable `db1798 + 98 → 256250`. The wrapper
   tests EAX and returns a Boolean. The callback ignores it. The direct
   CALL/JMP scan found one caller of the wrapper and no direct calls to
   `256250`. This does not exclude other indirect dispatches.
3. Early exits skip both acquisitions. `25628b` calls the destination view's
   `GetResource` into `[rsp+78]`, and `25629d` calls the cached source view
   into `[rsp+60]`. These become RDX and caller `[rsp+30]` respectively at
   `2562cd`. The remaining instructions return one and restore the stack.
   No pointer is published or released. For comparison, the neighboring
   color-copy path releases local results at `256186` and `256196`.
4. The persistent handles are initialized at `772862` and `7728aa` through
   `24c440 → 24ab90 → 253510 → 25cf80 → 2590e0`. The texture and view
   created at `2591e5` and `259245` occupy separate slots in the pair
   published at `259269`. Teardown at `7687b9` and `7687dd` calls
   `247c20`. The owning surface destructor `252190 → 252280` releases that
   pair once, texture at `25229d` and view at `2522ad`. Reset uses the
   same helper. Neither operation accounts for repeated copy results.

The [GetResource contract](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11view-getresource)
requires the caller to release each returned reference.
[CopySubresourceRegion](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicecontext-copysubresourceregion)
takes input pointers. In the bridge's pinned DXVK `4ea31ab2500c3f4`,
[the view](https://github.com/doitsujin/dxvk/blob/4ea31ab2500c3f4/src/d3d11/d3d11_view_dsv.cpp#L155-L157)
uses [ref](https://github.com/doitsujin/dxvk/blob/4ea31ab2500c3f4/src/util/com/com_pointer.h#L14-L19)
to call public AddRef. The view itself holds a separate private reference
until [destruction](https://github.com/doitsujin/dxvk/blob/4ea31ab2500c3f4/src/d3d11/d3d11_view_dsv.cpp#L110-L117).
[Texture2D](https://github.com/doitsujin/dxvk/blob/4ea31ab2500c3f4/src/d3d11/d3d11_texture.cpp#L1447-L1469)
returns the [device child's public count](https://github.com/doitsujin/dxvk/blob/4ea31ab2500c3f4/src/d3d11/d3d11_device_child.h#L85-L103).
[The copy](https://github.com/doitsujin/dxvk/blob/4ea31ab2500c3f4/src/d3d11/d3d11_context.cpp#L254-L331)
uses the textures and queues [internal images](https://github.com/doitsujin/dxvk/blob/4ea31ab2500c3f4/src/d3d11/d3d11_context.cpp#L4287-L4316)
without consuming either public reference. These public counts do not
measure GPU completion, allocation count or resident bytes.

### Identity and measurement

`depth_copy` counts completed copies, non-null inputs and equal non-null
pointers (`same_resource`). The verified instructions imply two
`inferred_get_resource_calls` per copy. The sum of non-null occurrences is
`inferred_unreleased_in_function`. Both counts exclude profiler probes.

Only the two opt-in CPU profiling modes enable this instrumentation. After
the original copy, the companion looks up a four-byte ID on each resource
using [GetPrivateData](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicechild-getprivatedata)
under DevBench GUID `81D0F323-9103-410C-9872-99ABB3BF8823`. Only
`DXGI_ERROR_NOT_FOUND` permits [SetPrivateData](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11devicechild-setprivatedata).
The companion verifies the exact size and value by reading the bytes back.
It never requests an interface, overwrites existing data, calls
`GetResource` or saves a COM pointer. Four bytes are too small to retrieve
[a Win64 interface entry](https://github.com/doitsujin/dxvk/blob/4ea31ab2500c3f4/src/util/com/com_private_data.cpp#L69-L96).
The private bytes die with the resource. A new texture at a reused address
has no tag and receives a fresh ID. This assumes ordinary object-local
private data and exclusive use of the DevBench key. An external deletion
would split a series. IDs are local to one process and persist across stops.

`object_lifetimes.tags_issued` counts attempts, capped at 64. Failed
writes or readbacks retire their IDs permanently. A full table still
recognizes existing IDs. Only one callback at a time accesses private data.
Overlapping probes skip COM work. No COM call runs under the tracker lock.
The worker freezes the bounded table and totals together at stop.

On each copy the companion checks both methods, calls `AddRef` at `+08`
then immediately balances that temporary reference with one `Release` at
`+10`, even for zero or inconsistent returns. A shared resource gets one
pair after both acquisitions. Both roles include that observation. This
adds diagnostic work to profiling and precludes FPS comparisons.

- `observed_refcounts` uses stride 1. For each role, `samples + skipped +
  pending` equals its non-null occurrences. Pending probes are excluded
  from object rows. `same_object_across_samples` is true if every occurrence
  has one verified ID, false for multiple IDs, and null for fewer than two
  occurrences, unidentified results or incomplete probe coverage.
- Each `object_lifetimes.objects` row has an `object_id`, first and last
  one-based copy ordinals and actual `source` and `destination` uses.
  Their sum is `get_resource_results`. Subtract `both_roles` for the
  number of distinct copies. `results_after_first_copy` excludes one or
  two references already present at the first observation.
- Per role and per object, `add_ref` and `release` give raw unsigned
  first, last, min and max returns, or null without a pair. An
  `inconsistent_pairs` event means AddRef differed from Release plus one.
  `release_delta` is signed last minus first, null below two samples.
  `decreases`, `unchanged` and `exact_steps` compare consecutive completed
  observations of this ID. An exact step rises by the number of results in
  the later copy, one or two. Raw counters remain available across gaps.
- `strictly_increasing` requires every step to rise.
  `matches_get_resource_growth` requires every step to be exact. Both are
  null for fewer than two samples, skipped pairs, inconsistent pairs or
  a zero Release return on that object. Any pending or unidentified result
  makes both verdicts null across the snapshot. `unidentified_source` plus
  `unidentified_destination` equals `tag_errors` plus `capacity_dropped`
  plus `contended_results`. All count results, including both roles of an
  untracked alias.

### Checking lifetime measurements on Oasis

The [live identity checks](phase0-followup.md#com-ownership-and-the-ao-control)
followed the same two resources across 17,708 copies on NVR v3.3.
Both public counts rose by one per copy after the first observation.
The Mac FX run with ambient occlusion off observed no depth copies.

Repeat the [PR15 native profile](phase0-live.md#d3d11-allocations-and-reference-observations)
with the rebuilt companion and CLI, `sweep --build "$TAG" --profile-only
--profile-draws --cpu-slices` and the same locations and settings. Verify
the receipt with `"$DB" verify "$ID" --command sweep --build "$TAG"` before
interpreting the bound `rt.json`. Check coverage and per-role identity
first. If the copy results fully explain growth on a stable pair with no
aliases, N copies yield N samples per object, N−1 exact steps and a
Release delta of N−1. For a replacement,
inspect each ID over its own interval. A positive aggregate delta can hide
drops or non-unit steps. Do not join IDs across fresh processes.

Even exact growth establishes only the change in observed public counts
between copies. Other owners may add or release references between probes
or after the last observation. COM [AddRef](https://learn.microsoft.com/en-us/windows/win32/api/unknwn/nf-unknwn-iunknown-addref)
and [Release](https://learn.microsoft.com/en-us/windows/win32/api/unknwn/nf-unknwn-iunknown-release)
returns are diagnostic and other implementations can obscure them.
`net_leak` stays null. Earlier schema 2 data cannot establish identity
retroactively.

## Offline checks

Run these from the DevBench root. The static check requires Python Capstone
and reads the specified PE without executing it. The optional Wine check
uses the [isolated synthetic client](../companion/README.md#build-and-test).

```sh
python3 companion/tests/rt_sites.py /tmp/nier-re/game/NieRAutomata.exe
x86_64-w64-mingw32-g++ -std=c++17 -fsyntax-only companion/tests/rt_abi.cpp
(cd companion/core && BLOOD_TOOLCHAIN=0.0.24 blood test --release)
BLOOD_TOOLCHAIN=0.0.24 blood test --release src/rt_profile_tests.blood
DEVBENCH_TEST_WINE="/path/to/bin/wine" BLOOD_TOOLCHAIN=0.0.24 BLOOD_NO_VERDICT_CACHE=1 \
  blood test --release src/companion_build_tests.blood
```

The Wine test exercises address reuse, aliasing, opaque counts, unavailable
methods, failed tag verification, reentrant probes, capacity and repeated
snapshots. The host receipt reader validates the emitted files. These checks
use static game bytes and synthetic objects. Live game timing,
startup coverage, resource populations and reference lifetimes still need
independent measurement.
