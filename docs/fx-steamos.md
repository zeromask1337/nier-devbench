# Running FX SteamOS from macOS

DevBench 0.6.0 has two Linux session layers and a Mac controller. A
`linux-nvidia` session runs on Linux x86-64 with NVML. An `fx-steamos`
session uses SteamOS ARM64, Gamescope, Proton and Venus. On Apple Silicon
`devbench fx` provisions a temporary guest and delegates the same sweep or
ABBA plan to that second layer. The Mac never runs a Linux session locally.

## Before running

Use [the macOS build dependencies](../README.md#macos-arm64-and-the-linux-arm64-guest),
OpenSSH, Python 3 and `sshpass`. Close FX Steam Launcher and free loopback
port 17920. The controller expects the installed app under `/Applications`
and a regular `~/Library/Application Support/es.fxgam.steamac/steamos.img`
on the same APFS volume as the layer and `/private/tmp`. There is no image,
share, remote host or VM executable override. Leave `DEVBENCH_BACKEND` unset.

**Use a trusted guest.** The private share uses virtio-fs, which the launcher
does not treat as a security boundary. The installed game, Steam login and
slot zero must already work. The clone isolates disk writes. Steam still goes
online and account activity may persist. Keep exports private, especially PNGs.
See the [guest contract](fx-steamos-smoke.md) for runtime versions and probes.

```bash
export BLOOD_TOOLCHAIN=0.0.24
./build.sh --cli-only
./build.sh --target linux-arm64
bin/devbench fx sweep --build stock --locations flooded_city --seconds 3 \
  --profile --capture --warmup 1 --out build/fx-sweep
bin/devbench fx abba --a stock --b stock --pairs 1 --locations flooded_city \
  --motion still --seconds 3 --profile --capture-once --warmup 1 --out build/fx-aa
```

Use `fx sweep --help` or `fx abba --help` for benchmark flags. A dry run
validates the plan without launching or issuing evidence. Each real command
owns one clone. `--out` names a new host directory, defaulting to
`build/fx-<timestamp>`. Guest results always go to private guest storage first.
Use `stock` or the already installed guest `fx-msaa` distribution. The latter
binds its guest layer digest and has no renderer source qualification.

## Ambient occlusion controls

A managed stock FX draw diagnostic accepts `--fx-ao on` or
`--fx-ao off`. A [stock engine comparison](engine-trials.md) with a pinned
host can apply the same setting to all four sessions. Run each mode in its own clone and verify each controller
ID with `"$DB" verify "$ID" --command fx --build stock`.

```bash
DB="$HOME/Projects/nier-devbench/bin/devbench"
for mode in on off; do
  "$DB" fx sweep --build stock --locations flooded_city,amusement_park,desert_center \
    --profile-only --profile-draws --fx-ao "$mode" --warmup 1
done
```

By default FX moves aside a [known problematic menu file](fx-steamos-smoke.md#c--private-stock-game-and-companion)
in the copied prefix. This bypasses the successful menu-load path to
`0x9C75AF` that applies the saved graphics settings. The tested image had
AO selected and AA set to 8×, above FX's 4× limit. The override keeps
the copied menu and sets 2560×1440, AA off and the requested AO value
in the private copy of `SystemData.dat`. The original crash cause remains
unresolved.

The summary's `fx_ao` records the staged settings read back before launch.
To check actual rendering, inspect each profile's `per_frame[].ao_draws`,
`passes.R12-R16_AO` and `pass_hotlists.R12-R16_AO`. See the
[verified controls](phase0-live.md#fx-ambient-occlusion) for the observed sequence.

## Lifecycle and evidence

1. Blood checks the guest CLI, profiler, DLL, layer manifest and location
   catalog and hashes each one. The transport copies those five files and, only for a stock engine trial, the pinned host and forwarding adapter.
   It checks the hashes after staging and in the guest before and after the
   run. A bounded `/bin/cp -c` creates a private clone. Device, size and
   inode checks precede password retrieval and boot. The layer is read-only.
2. The headless VM uses KosmicKrisp, launcher-default CPU and RAM, and a
   private share at `/home/steamos/MacShare`. The SSH master uses an ephemeral
   port, private known-hosts file and pipe to `sshpass -d`. Its IPC forward
   binds 127.0.0.1:17920. The controller passes arguments as data through the
   share and sets `DEVBENCH_IPC_PORT=17920` in the guest. The controller
   waits for Steam login and allows up to 90 seconds for initial boot load
   to pass the normal guest guard before starting the first session.
   Session, warmup and measurement thresholds stay unchanged.
3. After the last session stops, the guest requests a post-run observation.
   The Mac publishes `host-telemetry.json` by rename. The guest waits up to
   45 seconds, binds the digest via `DEVBENCH_HOST_TELEMETRY`, then verifies
   its own receipt. This observation covers the run through game teardown,
   before guest verification and poweroff. The VM log is checked again after
   shutdown. Raw logs and credentials stay out of the export.
4. The transport requests poweroff through the master, reaps the tracked
   process groups and removes the private directory. The transport tracks
   group membership and leader start times so an expired SSH retry cannot
   turn a reused group ID into a teardown target. A failed guest command
   returns a bounded error category. Camera failures identify the mismatched
   field. A phase mismatch may include the numeric gameplay group and the
   CRC32 of the observed subphase. Location strings, raw subphases and
   paths stay inside the guest. Managed FX travel allows up to 90 seconds
   per jump for cold loads. It never resubmits a jump. A simultaneous
   teardown failure preserves that category and blocks export. The Mac checks the
   original guest receipt against its ID, confirms the exact guest arguments
   and build stages, and maps guest artifact hashes to local copies. Only then
   does it issue a controller receipt in the Mac evidence store.

Use [`fx sweep --profile-only --cpu-slices`](cpu-profiling.md#live-check)
for a guarded stock CPU diagnostic. Only this mode accepts `result/cpu.csv`.
The guest combines the recorded segments into one bounded CSV. Use
`--cpu-segment-rows 128` for a short rollover check. The controller checks
the original segment hashes, combined CSV, row and stop counts, and timer
coverage against the guest receipt and recording status. When the guest
reports `rt_tracking`, it also requires [`result/rt.json`](rt-telemetry.md)
and checks its digest, resource totals and depth-copy samples. No FPS
windows are collected.

The export contains `result/summary.json`, any captures, `guest/<id>.json`
and `guest/<id>.out`, `host-telemetry.json` and `vm.json`. Keep the absolute
export path and the Mac evidence store intact. Verify the **controller** ID
printed by the Mac, using the same `NVR_DEVBENCH_STATE_ROOT` if overridden.

```bash
bin/devbench verify "$ID" --command fx --build stock
bin/devbench compare build/fx-aa/result
bin/devbench report build/fx-aa/result --out build/fx-aa/report.html
```

The controller receipt binds the running Mac binary, bundle hashes, launcher
revisions, guest ID, attachment and exported files. These are local integrity
records without signatures. Offline verification checks the saved digests
and files without needing a running VM or the original installed binaries.
The controller uses `macos-fx-steamos-arm64`. The unchanged summary and
guest receipt use `linux-arm64-venus-apple-m4`. Both have
`qualification_tier=exploratory`, `nvml_available=false` and `msaa_max=4`.
They cannot enter a native NVIDIA qualification or a strict timing comparison.
The [Venus limitations](fx-steamos-smoke.md#b--venus-and-the-profiler)
include deferred tiling, uncalibrated timestamps and absent pipeline statistics.

## Stock A/A observation on 2026-12-30

This is one **exploratory DevBench compatibility and repeatability check**
with stock Proton on both arms. No NVR renderer was tested. The Mac mini
used macOS 27.3, a 10-core Apple M4, 16 GiB RAM, FX 1.12.1
(`b131bc3aa9`) and KosmicKrisp `0x8b48d496`. The first boot ended before
telemetry with an undiagnosed guest error. A new clone completed the
one-block command above in 355 seconds, including startup and shutdown.

| Flooded City, still | FPS | P99 frame time (ms) |
| --- | ---: | ---: |
| A1 | 21.05 | 48.028 |
| B1 | 20.57 | 49.726 |
| B2 | 21.17 | 47.974 |
| A2 | 20.79 | 48.928 |

The four three-second windows spanned 0.60 FPS. Pooled A was 20.92 FPS
and pooled B was 20.87 FPS (−0.24%). The two pairs moved in opposite
directions. Mean P99 increased by 0.372 ms. All four scene checks reported
`enemy_ai_unfrozen` and `combat_unknown`, so the summary explicitly marks
the run **non-comparable**. One block cannot establish a noise floor.
All four protected-path checks succeeded. Eight guest guards, four warmups,
four PNGs and four valid 24-frame bursts with zero residual ticks were
present. Each burst recorded 10,488 queries.

Host swap use rose from 10,863.62 to 12,306.06 MiB (+1,442.44 MiB).
The system-wide free percentage from `memory_pressure -Q` fell from 73%
to 40%. The two `pmset -g therm` samples reported no recorded thermal
or performance warnings and no CPU power status. They provide no
continuous temperature or throttling data. No critical VM log event or
timestamp heap exhaustion was detected. The source disk's device, inode,
size, mtime and ctime stayed unchanged across the run.

Local controller evidence
`a9bde6975d883e579b202bf79a58c78daff789d0bfa6c60c134aefe1f784a6bf`
binds guest evidence
`5b6aa2ec61ff8a259f96ea857325c5c4333f94c48c7dfde7a739fb2e4424fd8b`.
The run used the binaries from `ad515f3` and the diagnostic changes in
`084b95b`, with `--out build/fx-stock-aa`. The Mac reverified the export
and generated an exploratory comparison and HTML report after teardown.
