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

**Schema 2** adds sampled COM return values. Verification also accepts
schema 1, which has `observed_refcounts: null`. Both versions cover
successfully returned game resources. The tracker cannot count a
texture that was created and discarded inside a failing factory. The totals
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

`depth_copy` counts completed copies, non-null source and
destination arguments and equal non-null pointers. In the verified body,
`25628b` and `25629d` call view slot +38, `GetResource`. Their output slots
become the destination in RDX and source at caller RSP+30. The function
has no matching `Release` before returning. Early exits skip both calls.
`inferred_get_resource_calls` is twice the copy count.
`inferred_unreleased_in_function` assigns one reference to each non-null
result according to the [GetResource contract](https://learn.microsoft.com/en-us/windows/win32/api/d3d11/nf-d3d11-id3d11view-getresource).
These fields describe the original game routine and exclude the probes.

After the original copy returns, the profiler samples non-null occurrences
1, 65, 129 and so on independently for `source` and `destination`. If both
roles refer to one resource, each probe completes separately. The profiler
checks both IUnknown methods, calls `AddRef` at vtable offset `0x08`, then
balances just that temporary reference with `Release` at `0x10`. Both
calls run outside the tracker lock. The profiler never calls `GetResource`,
releases a game reference or retains an object pointer.

`observed_refcounts` reports a `stride` of 64 and the following per role.

- `samples` counts completed pairs. `skipped` counts scheduled probes with
  missing COM methods. `pending` counts probes still in progress at the
  snapshot. Their sum equals the non-null occurrence count divided by 64
  and rounded up.
- `add_ref` and `release` record raw unsigned 32-bit returns, with `first`
  and `last` in publication order and independent `min` and `max`. Both
  ranges are null until a pair has completed. Zero is a valid observation.
- `inconsistent_pairs` counts cases where the `AddRef` return differs from
  the `Release` return plus one. Other threads can change references between
  the two calls. A mismatch never triggers an extra release.

Microsoft documents [AddRef](https://learn.microsoft.com/en-us/windows/win32/api/unknwn/nf-unknwn-iunknown-addref)
and [Release](https://learn.microsoft.com/en-us/windows/win32/api/unknwn/nf-unknwn-iunknown-release)
return values as diagnostics. A role can refer to different resources over
time, and external releases are unknown. The snapshot leaves
`same_object_across_samples` and `net_leak` null. Even rising returns cannot
establish a net leak.

## Offline checks

Run these from the DevBench root. The static check requires Python Capstone
and reads the specified PE without executing it. The optional Wine check
uses the [isolated synthetic client](../companion/README.md#build-and-test).

```sh
python3 companion/tests/rt_sites.py /tmp/nier-re/game/NieRAutomata.exe
x86_64-w64-mingw32-g++ -std=c++17 -fsyntax-only companion/tests/rt_abi.cpp
(cd companion/core && BLOOD_TOOLCHAIN=0.0.24 blood test --release)
BLOOD_TOOLCHAIN=0.0.24 blood test --release src/rt_profile_tests.blood
DEVBENCH_TEST_WINE="/path/to/bin/wine" ./companion/build.sh --check
```

These checks use static game bytes and synthetic objects. Live game timing,
startup coverage, resource populations and reference lifetimes still need
independent measurement.
