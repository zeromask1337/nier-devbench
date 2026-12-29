# FX SteamOS ARM64 runtime contract

Validated on 2026-12-29 with FX Steam Launcher 1.12.1, Apple M4 and the
Steam build 26534214 of NieR:Automata. This is a DevBench compatibility
probe using stock Proton. It does not qualify a renderer, GPU timing accuracy
or a benchmark session.

For managed sweeps and stock A/A runs use the [macOS FX controller](fx-steamos.md).
The lower-level probes below exercise individual integration points.

## Reproduce on the Mac

Use a trusted, stopped FX guest with Steam auto-login, an installed game and
a working first save slot. Steam goes online during boot. The APFS clone
isolates disk changes. It cannot isolate online Steam account activity.
The launcher warns that virtio-fs is not a security boundary. Only a
temporary staging directory is shared. Results include private game images.

Use the [macOS build dependencies](../README.md#macos-arm64-and-the-linux-arm64-guest),
OpenSSH, sshpass, timeout and a free loopback port 17920. Run from the checkout.

```bash
export BLOOD_TOOLCHAIN=0.0.24
./build.sh --cli-only
./build.sh --target linux-arm64
./tests/fx-smoke.sh --clone-only
```

[The host script](../tests/fx-smoke.sh) accepts no disk override. It checks
APFS and device identity, uses `/bin/cp -c` from the default FX image to
a new private directory, and rejects a symlink or the original inode.
Only the copy goes to the password helper and VM. The helper emits several
fields. Extract just the password in memory. Keep the master socket and
host key file private and bind both forwards to loopback. On exit the script
stops its user service, requests shutdown, terminates its VM and helper
groups if necessary, and removes the clone. The output stays in an ignored
`build/fx-result.*` directory. Command receipts are verified on the machine
that produced them. The original guest state disappears with the VM.
The [managed backend test](#managed-guest-backend) also saves copies of
the verified guest receipts.

**Pass the bundled layer explicitly.** With only the clone as an explicit
disk, the initramfs reported bare Frame userspace. Only Freedreno was
registered, Vulkan found no GPU and Gamescope kept failing. The tested
boot arguments, using the script's private paths, are

```bash
"$vm" --disk "$disk" --disk "$layer:ro" --headless --ssh-port "$port" \
  --share "$share" --share-mount /home/steamos/MacShare --no-share-library \
  --no-lan-remote-play --vulkan-driver kosmickrisp --log "$tmp/vm.log"
```

Here `vm` is the app's `Contents/MacOS/steamac-vm` and `layer` is
`Contents/Resources/steamac-layer.img`. The latter mounted as vdb with
content ID `5af9c40545e63591`. The home volume was vda8. The share mounted
as virtiofs. Keep the prefix, executable, logs and profiler control files
on guest storage. Copy completed artifacts across the share.

## A · Guest and session

| Checked inside the clone | Observed |
| --- | --- |
| SSH | `steamos@127.0.0.1`, forwarded port, home `/home/steamos`, runtime `/run/user/1000` |
| OS | SteamOS 0.5.11 build 20261201.6121205, kernel 7.2.9-steamac aarch64, glibc 2.43 |
| Display | `/usr/bin/gamescope` 3.16.30-4, `/usr/bin/Xwayland` 24.1.9-1.6, `/usr/bin/Xvfb` 21.1.21-1 present |
| Isolation | `/usr/bin/bwrap` 0.11.0-2, `/usr/bin/systemd-run` 257.7-2.5, user service test exited 0 |
| Sound | `/usr/bin/pactl` libpulse 17.0+r98+gb096704c0-1, `/usr/bin/pipewire` 1.6.8, PulseAudio on PipeWire |
| Steam | `/usr/bin/steam` package 1.0.0.85-5, actual process `~/.local/share/Steam/steamrtarm64/steam` |
| Runtime | `SteamLinuxRuntime_4-arm64/run`, depot 4.0.20261110.268882, pressure-vessel 0.20261110.0 |
| Proton | `Proton 11.0 (ARM64)/proton`, proton-11.0-3-arm64 |
| Game | `/home/steamos/.local/share/Steam/steamapps/common/NieRAutomata` |
| Optional MSAA distribution | `/home/steamos/NVR/arm64` contains `check-gpu`, `run.sh`, `build/nier.json`, `build/nier.so`. Presence only. |

Both runtime and Proton directories sit alongside the game under
`steamapps/common`. The guest CLI printed help and planned four sessions
for an offline one-block ABBA dry run. The game used the already-running
Steam client. Headless boot started `gamescope-session.service`, Steam and
two Xwayland servers. Check the process behind `~/.steam/steam.pid` and
the FIFO `~/.steam/steam.pipe`. A stale FIFO can exist before login.
Wait for a new logged-on event this boot without exporting Steam logs.

## B · Venus and the profiler

`/usr/share/vulkan/icd.d/virtio_icd.aarch64.json` selects
`/usr/lib/libvulkan_virtio.so`, mapped via `/run/host/usr/lib` in the
game container. Vulkan tools 1.4.363.0-4 reported Virtio-GPU Venus (Apple M4),
Mesa 26.3.2, 64 timestamp bits and period 41.6667 ns. The profiler recorded
41.6666679382 ns. No conversion to hardware performance claims is warranted.

Keep the manifest next to the AArch64 shared object. Set
`VK_ADD_LAYER_PATH=$root/db/layers`, `VK_INSTANCE_LAYERS=VK_LAYER_LOCAL_nier_devbench`,
`DEVBENCH_PROF_DIR=$root/prof` and `DEVBENCH_CAPTURE_ENABLE=1`.
Set `DEVBENCH_PROF_ANY_PROCESS=1` only for the lightweight client.
`vkcube --wsi xcb --width 640 --height 480 --c 90` on :0 logged 90
successful presents and produced a lossless readback. Gamescope supplied
2560×1440. A separate four-frame cube burst skipped four events and
recorded zero queries. Use the game to test timestamps.

In Flooded City the exploratory run produced the following results. Each
burst had zero missing and skipped queries, available ordered render
endpoints, analyzer `valid=true` and `zero_residual_ticks=true`.

| Request | Queries | Closed render events |
| --- | ---: | ---: |
| `profile play 4` | 1,940 | 194 |
| `profile_draws draws 4` | 6,538 | 186 |
| `profile_draws full 24` | 38,270 | 1,126 |

The first fully automated clone run logged 3,721 game presents and verified
1,580 queries across 194 render events for the four-frame burst. Its
24-frame draw burst closed 1,164 render events across 50,746 queries.
A second clean boot with the final harness logged 3,734 presents. The
four-frame burst used 1,820 queries with 194 closed render events and the
24-frame draw burst used 50,398 queries with 1,164 closed render events.
Both reported zero missing, skipped or residual ticks. The exact counts
vary with scene activity. No counter exhaustion or device loss was
observed at these sizes. This
does not establish the maximum heap capacity. The analyzer's residual flag
tracks missing queries. It does not prove a calibrated GPU clock. Apple M4
TBDR/KosmicKrisp deferred-tiling semantics also limit per-draw `profile_draws`
interpretability inside render passes, stock Proton only exercised 1× MSAA
(M4 caps MSAA at 4× with no `pipelineStatisticsQuery`), and NVML is absent
in the guest.

## C · Private stock game and companion

[The guest script](../tests/fx-guest.sh) contains the launch environment.
It copies the executable and x64 proxy, links only `data` and
`steam_api64.dll`, and copies `steamapps/compatdata/524220` with
`cp -a --reflink=auto` to a new private prefix. The save directory below
that prefix is `pfx/drive_c/users/steamuser/Documents/My Games/NieR_Automata`.
Reject redirected save directories before changing any file.

The copied 1,128-byte `GameData.dat` on this image reproducibly triggered
a read at address 0x10 in the game at 0x140255EE4 around frame 1,208.
Removing both proxy and profiler reproduced the same exception. Removing
only the slot failed too. Moving aside **only the private copy** of
`GameData.dat` with SHA-256
`ac0ad6597b5a79e91f267c26e37843de88575cd5bb5dd2510b7a18932759911e`
let the game regenerate it and load the original `SlotData_0.dat` with
`SystemData.dat` intact. The underlying game fault is unresolved. Do not
generalize this workaround to unrelated saves or the Steam prefix.

Use a transient user service, `DISPLAY=:1`, X11, no Wayland display,
App ID 524220, the private Steam compatibility paths, `WINEDLLOVERRIDES=xinput1_4=n,b`,
`WINEPATH=Z:$root/game`, `DEVBENCH_IPC_PORT=17920` and the private
companion log. From the staged game directory run

```bash
exec "$runtime/run" -- "$proton/proton" run "$PWD/NieRAutomata.exe"
```

[The probe](../tests/fx-probe.py) checks the game's window class and
`_NET_WM_PID` against the frame log PID. Set the window's `STEAM_GAME`
on :1 and root `GAMESCOPECTRL_BASELAYER_APPID` on :0 to 524220.
Wait for `GAMESCOPE_FOCUSED_APP=524220` before using XTest. A visible
window alone left Steam (769) in focus. Check X focus on both key edges.
Return at title state/step 2/6, 3/2 and 4/1, then Left, Return and
Return at state 7 loaded slot zero. Recheck state before retrying any
dismissal. Loading can pause simulation ticks while presents continue.

The staged executable matched SHA-256
`09854c2d45d9a72e66357e72f50cee379bb2eafe35b3d64e5e88f4eddc8613fa`.
The harness checks the hash separately. The proxy logged successful
signature verification and installed both hooks after the 23 checks in
`companion/core/src/offsets.blood`. The process mapped `libarm64ecfex.so`,
the staged DLL, profiler and Venus. The first near-page candidate
0x1418c0000 was mapped `r-xp`, consistent with the allocator's RW to RX
transition. The two callbacks at RVAs 0x75FF29 and 0x743CF6 advanced
both counters. In the exploratory run a host `warp flooded_city` returned
phase 512, `80_30_AB_Submerge_City`, 5,493 ticks and 5,732 camera
commits. Guest camera lock and still succeeded. Host orbit360 changed
the eye while holding the target fixed through the SSH forward. The final automated run used
guest warp, lock and still with host state and orbit360. Its warp returned
1,178 ticks and 1,369 camera commits.

## D · Host analysis and integration boundaries

Publish requests by rename. Wait for the marker, then for the buffered
frame log to cover the burst. The guest runs
`devbench analyze capture prof/frame.ppm --out prof/frame.png` on the
completed P6 readback. The command refuses an existing output and records
the PNG digest. On macOS use `bin/devbench analyze tail "$out" 0 9223372036854775807`
to check frame coverage, run `bin/devbench analyze profile` on each
copied burst's `.done` path and compare PPM to PNG with `bin/devbench diff`
and `--metrics-only`. The exploratory comparison covered 2560×1440 with
zero maximum channel delta and zero RGB RMSE. The harness verifies each
receipt's command, arguments and status before accepting its output.

## Managed guest backend

After the builds above, run `./tests/fx-smoke.sh --clone-only --backend`
on macOS. This mode uses the same APFS, read-only layer, private share,
SSH and teardown safeguards. The [managed test](../tests/fx-backend.py)
uses the CLI for launch, title navigation and cleanup. It checks slot zero,
Flooded City, camera control, a four-frame burst, lossless PNG conversion
and a separate sweep with a 24-frame draw burst. It verifies the command
receipts, checks that Steam and Gamescope survive both launches, and checks
for leftover game units and prefixes. It copies receipts, command outputs,
the PNG and sweep directory to the ignored private result directory.
Verify in the guest before shutdown. The copies preserve guest paths and
cannot be reverified in place on the Mac.

The [guest CLI examples](../README.md#choosing-an-execution-backend) assume
an already booted, logged-in clone. The backend never manages the VM.
It always loads the companion and profiler, including for a plain
`session start`, because the frame log identifies the process that owns the
game window. Wine can create several windows with the same class and PID.
Require the exact game title too. During cleanup restore the previous
Gamescope base layer only if the override still points at 524220.
A separate Xvfb trial stalled at 1600×900.

For `--build fx-msaa`, the backend copies `nier.json` and `nier.so` into
the session, verifies the relative manifest path and AArch64 ELF header,
and checks the game process mapped the staged library. Receipts bind the
two file digests. This is a guest distribution, with no renderer source
or build qualification. The managed smoke runs stock only.

### Guest checks and evidence

Before launch and during guarded windows the guest checks for active
compilers, a one-minute load average no higher than twice the number of
logical CPUs, and at least 512 MiB of available memory. These are local
screening thresholds. They do not measure host contention. Guest samples
and warmup records contain no GPU clock, temperature, P-state or throttle
readings. Optional `DEVBENCH_HOST_TELEMETRY` names a regular file at an
absolute, symlink-free path in the guest. The caller must finish publishing
it before the sweep or ABBA command completes. DevBench binds its digest
as an attachment without interpreting it or changing the tier.

The receipt and summary identify `fx-steamos`, `linux-arm64-venus-apple-m4`,
`qualification_tier=exploratory`, `nvml_available=false` and `msaa_max=4`.
Keep the Venus timestamp, deferred tiling and pipeline statistics caveats
above in mind. The backend selector is recorded separately from the
command-first `argv`. Queue journals bind the backend and executable.
History excludes foreign receipts and never selects an FX release baseline.

The [controller](fx-steamos.md) manages the VM and loopback forwarding,
sets `DEVBENCH_IPC_PORT=17920` in the guest and waits for the final host
observation before sealing the guest receipt. Only controller exports include
the additional binding needed for offline verification on the Mac.
