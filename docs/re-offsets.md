# NieR DevBench · Steam x64 address book

Static investigation of `NieRAutomata.exe` with SHA-256
`09854c2d45d9a72e66357e72f50cee379bb2eafe35b3d64e5e88f4eddc8613fa`.
No game launch, process attachment, patches, save access or live tests. The
[companion address book](../companion/core/src/offsets.blood) carries the machine-readable
layouts, the original 38 patterns and the optional CPU table below. The
runtime verifies 23 base patterns before enabling the companion. Names
describe observed use.

**Confidence.** Addresses, bytes, reads, writes, call edges and asset spellings
below were checked directly. Interpretations of control flow are identified as
such. The proposed hooks have no runtime certification. Thread IDs, event
ordering under mods, scene compatibility, collision safety and lack of visible
camera motion require runtime tests. Keep writes disabled until those tests pass.

## Addressing and validation

All addresses below are hexadecimal **RVAs** except field offsets marked with
`+`. Add the loaded main module base once. The preferred base is `140000000`,
stock SizeOfImage is `18BE000`. Direct objects live at the RVA itself. A pointer
slot requires one 64-bit load. Win64 passes argument slots in RCX, RDX, R8, R9
or the corresponding XMM register for floats, with 32 bytes of caller shadow
space. Preserve stack alignment, nonvolatile registers and the original return.
The ABI aliases describe observed calls and do not establish C++ source types.

I parsed the PE, indexed LLVM Intel-syntax disassembly, followed RIP references,
direct calls, x64 unwind entries, RTTI locators and vtable pointers, then read
the signatures back from file bytes. Reproduce an individual check with
`llvm-objdump -d --x86-asm-syntax=intel --start-address=0x140743ceb --stop-address=0x140743cfb "$EXE"`.
For file-backed bytes use `raw + (rva - sectionRva)` within the section.

| Section | RVA | Raw | File-backed size |
|---|---:|---:|---:|
| .text | 1000 | 400 | C1A000 rounded, C19FCC virtual |
| .rdata | C1B000 | C1A400 | 2E8800 rounded, 2E86AE virtual |
| .data | F04000 | F02C00 | BB600 |
| .pdata | 17AF000 | FBE200 | 9D3EC virtual |

Large globals beyond initialized .data are zero-filled at load. Their evidence
is the instructions referencing them. They have no corresponding on-disk value.
Compare `code::<site>.matches(base, mappedSize)` only after verifying image
identity, bounds and readable mappings. Also compare the relevant vtable slot
to the relocated function pointer. Refuse mismatches and never search for an
arbitrary matching prefix. Some signatures cover a caller or include relative
instructions. They do not give a universal trampoline length. NVR's
`bridge/menu.py` creates a different image with a new section at `18BE000`.
Validate an explicitly approved derived image separately, including the original
source hash, its own identity and all site checks. The stock file hash cannot
authenticate a modified copy.

## Proxy imports

`objdump -p` and the PE thunks give this complete static import set for the
two candidate libraries. WINMM imports use names. Their hints are not ordinals.

| DLL | IAT slot | Import | Resolution or hint |
|---|---:|---|---|
| XINPUT1_4.dll | C1B6F8 | ordinal 3 | XInputSetState, call at 2775F0 |
| XINPUT1_4.dll | C1B700 | ordinal 2 | XInputGetState, call at 278D2F |
| WINMM.dll | C1B6D8 | timeBeginPeriod | hint 0086 |
| WINMM.dll | C1B6E0 | timeGetTime | hint 008A |
| WINMM.dll | C1B6E8 | timeEndPeriod | hint 0087 |

The two XInput thunks contain `8000000000000003` and
`8000000000000002`. I checked the export names with `llvm-readobj --coff-exports`
on the installed Proton Experimental and Proton 11.0 x86_64-windows XInput DLLs. **Prefer
XINPUT1_4 for this EXE.** A proxy must preserve the ordinals, even if it also
exports the names. The real DLL exports more functions. Resolve the real module
from the system directory outside loader lock, reject a handle to the proxy
itself and test Proton's actual override order. A bare same-name forwarder can
recurse. `bridge/run.sh` stages D3D11/DXGI and optionally DINPUT8 with
AutomataHighFPS. No direct filename overlap exists. Dynamic clients, Steam
overlays and proxy chaining remain untested. `bridge/deps/AutomataHighFPS.ini`
was absent.

## Which thread and where to intercept

The EXE separates the window/render loop from scheduled game work. Calling
engine methods from a pipe reader, DllMain or Present has no supporting evidence.
Capture and compare thread IDs on the following paths before enabling mutations.

| Site | Bytes | Observed role |
|---|---|---|
| 75FF29 | `E8 C2 0C 00 00` | Normal-state call to 760BF0. RCX = base + 102A360 |
| 760BF0 | `48 89 5C 24 08 57 48 83 EC 60 8B 41 10 48 8B D9` | Scene tick, 16 complete entry bytes, integer result |
| 763450 | `40 55 48 8B EC 48 83 EC 30 48 C7 45 F0 FE FF FF FF` | Normal simulation branch from 760EDF |
| 721DF0 | `40 55 53 57 48 8D 6C 24 B9 48 81 EC F0 00 00` | Camera virtual update, slot +10 |
| 743CF6 | `E8 95 04 A4 FF` | Final camera call to 184190, returns to 743CFB |
| 184190 | `48 83 EC 38 41 8B C0 4C 8D 49 30 44 8B D2` | Camera commit, 14 complete entry bytes |

**Suggested IPC drain.** Interpose the regular-state call at `75FF29` after
checking its entire context at `75FF22` and the callee. Call the original
exactly once and preserve EAX. A post-call drain can recheck state and submit
one request for the next update. Stop processing mutations after any scene
change. The alternate call at `75FE4D` runs during transition state 2.
The scheduler can skip or repeat work relative to presentation. Do not equate
one invocation with a displayed frame. Use a thread-local recursion guard and
never block simulation waiting for IPC.

Evidence for the distinction follows.

* `75EE10` loops back at `75F21B`. Its `75EEB1 → 26CA70 → 26CC7D → 26E360`
  path pumps PeekMessageA / DispatchMessageA at `26E4BE / 26E4E4`. It also
  schedules work at `75EFBE` and waits at `75F0AD` or `75F0C7`.
* `76223D..76224B` registers `75FC50` with the scheduler. That loop yields
  at `76004C → 26FBA0` using ReleaseSemaphore and WaitForSingleObject.
  The state-1 branch enters `760BF0` then, on the ordinary path, `763450`.
  It dispatches phase-object work at `763875 → 862B40`, resolves the player
  at `763904` and invokes camera processing at `763A17 → 725200`.
* The phase state machine itself runs through `75EA26 / 75EA41 → 763170`,
  `7632D0 → 8645D0 → 862540`. These paths do not prove a single OS thread
  owns every operation. Use the simulation context and verify ownership at
  runtime. The message pump is useful for telemetry only.

## CPU telemetry and optional calls

**Static and runtime evidence.** The CALL bytes, destinations and callee
entry patterns match Steam build 26534214 with the SHA-256 above. All 14
timers fired in the [stock Proton checks](cpu-profiling.md#live-check).
In the two-location check, gameplay skipped exactly the 50 ticks with a
nonzero veto. Both states of bit 29 were observed without writing to it.
The manager and HAP interpretations below still rely on static analysis.
The [CPU profiler](cpu-profiling.md) reads these locations after the normal
scene call, before processing companion mutations.

| RVA | Read | Interpretation |
|---|---|---|
| `100d3c0` | f32 | HAP millisecond accumulator updated at `3effa9` |
| `1029850`, `1029854` | u32 each | Entity handle capacity and live count |
| `12504cc` | u32 | Nonzero simulation veto associated with an unfinished high-grid cell |
| `1017b28` | pointer | EmBase manager, vtable RVA `c9d8b8` |
| `101f4b0` | pointer | NPC manager, vtable RVA `ca6558` |
| `1029b10`, `1029bbc` | u32 each | Bit 29 in either word indicates native enemy suppression (`Mrb_StopObj`) |

Manager slots require a non-null aligned pointer in readable committed
storage through offset `+1f`, the expected relocated vtable and a u64
registration count at `+18` no greater than 256. No pointer is retained.
The profiler leaves enemy suppression under engine control. In the stock
image the category `20000` branch at `4a03cd` leads to bit 29 tests at
`4a0478` and `4a0484`. Either word can select the stop path. The native
set at `345093` also sets mask `10` in a separate object word. The clears
at `343e1b` and `34db53` also clear that object mask. A global bit change
alone would bypass that bookkeeping. The [live observations](cpu-profiling.md#rotation-and-native-stop-observations)
separate the two sources and filter out vetoed ticks and skipped gameplay
calls. The CSV has no loading-state column. The observations cannot establish
safe ownership, restoration or actor-specific effects.

| Timing | Site RVA | Original bytes | Callee RVA |
|---|---|---|---|
| `scene_tick` | `75ff29` | `E8 C2 0C 00 00` | `760bf0` |
| `gameplay_tick` | `760edf` | `E8 6C 25 00 00` | `763450` |
| `layout_stream` | `763779` | `E8 32 4C 0C 00` | `8283b0` |
| `pre_callbacks_hap` | `763856` | `E8 75 AD FF FF` | `75e5d0` |
| `combat_hit` | `7638f3` | `E8 08 A6 06 00` | `7cdf00` |
| `behavior_p1` | `763922` | `E8 29 0E D8 FF` | `4e4750` |
| `behavior_p2` | `763947` | `E8 A4 D5 D9 FF` | `500ef0` |
| `obj_collision` | `76396b` | `E8 E0 A5 09 00` | `7fdf50` |
| `world_collision` | `76397c` | `E8 1F 4D 06 00` | `7c86a0` |
| `behavior_p3` | `763988` | `E8 D3 D9 D7 FF` | `4e1360` |
| `behavior_p4` | `7639f0` | `E8 1B D8 D7 FF` | `4e1210` |
| `camera` | `763a17` | `E8 E4 17 FC FF` | `725200` |
| `behavior_p5` | `763a39` | `E8 72 EA D0 FF` | `4724b0` |
| `vfx_update` | `763b2e` | `E8 6D E6 FE FF` | `7521a0` |

Only the first row is part of the default pair with camera commit at
`743cf6`. With `DEVBENCH_CPU_PROFILE=1` the guard also checks the gameplay
entry, all 13 extra calls and 12 bytes at each destination. It rechecks
after suspending peers and prepares every selected page before writing
any call. The near page goes from writable to executable before use.
The optional stubs supply an index in R9B. The pre-callback uses RCX,
XMM1 and R8D, and the object calls use RCX. Gameplay, layout, world
collision, camera and VFX have no observed input arguments at these sites.
The optional callers discard the return. The scene adapter preserves EAX.
Other paths to the same functions, including world collision at `76398f`,
are outside this instrumentation.

### Render and job timers

The profiling path also checks the following instructions in Steam build
`26534214`. All addresses are RVAs. The indirect dispatches keep their
original return address. Their stubs replay displaced argument setup and
tail-call the compiled Win64 adapters.

| Measurement | Rewritten range start | Original bytes | Target |
|---|---|---|---|
| Serial replay | `75E7ED` | `E8 AE 00 AF FF` | `24E8A0`, enclosing the indirect call at `24E920` |
| Full GC | `34DC3D` | `E8 EE 4B F5 FF` | `2A2830` |
| Lane 0 | `270D1A` | `48 8B 50 28 FF 50 20` | Dispatch at `270D1E` |
| Join | `270D3D` | `FF 15 95 A5 9A 00` | `WaitForSingleObject` through the game IAT |
| Worker | `270DA9` | `33 C9 FF 53 20` | Dispatch at `270DAB` |

The job registration at `75EF37` loads `75EDB0` (MainDraw). The timing
adapter identifies that job by its callback address. It leaves the entry
untouched. The seven calls to the state flusher at `2554F0` are `255F4D`,
`256D0B`, `256DEB`, `256EE3`, `256FE3`, `257102` and `2571B2`. See
[the exact signature table](../companion/core/src/offsets.blood) and
[interval semantics](cpu-profiling.md#render-gc-and-job-intervals).

The four [resource probes](rt-telemetry.md#verified-sites-and-abi) share
the same installation transaction. This gives 31 sites when profiling and
two in ordinary sessions. The depth-copy call shares a page with several
flusher calls. The installer checks every selected site, makes each page
writable once, and restores protection before resuming the process.

## Scene changes and phase records

**Full change.** The short engine wrapper at `7613E0` takes the direct scene
object `102A360` in RCX, integer group in EDX and a NUL-terminated narrow
subphase in R8. For example, use `0x100` and `70_AB_Amusement_Park`.
`865EA8..865EBC` passes the name at record +24C and group at +248 this way.
The wrapper constructs six dwords `{0,0,120,0,0,0}` and passes their address
in R9 to `7614A0`. That routine resolves a null name via `85DFB0`, stages
the destination via `85F200`, starts the fade, stores its ID, sets scene state
2 at `761716`, and returns 1. This indicates submission only. Never pass
group -1 as a normal destination. Validate the pair before calling and limit
names to 31 bytes plus NUL. The game copies to a 32-byte buffer at `85F25D`.
No evidence that story prerequisites or saves are isolated by this operation.

**Action trace.** `PhaseJumpAction` at `C33A70` has registration `BC77E`,
name getter `3870C0` and vtable `C3FF60`. Its parser at `397330` binds
+48 type, +B8 phase, +C0 subPhase, +C8 parameters. Its +48 virtual slot points
to `3A4860`. Type 1 reaches the extended request at `3A4991` with the name
through [+C0] then +28. Type 0 reaches `85F290` at `3A4A85`.
`SubPhaseAction` at `C33AE8` has registration `BDC0E`, getter `387210`,
vtable `C3FFF8`, handler `3A71A0`. Helper `3AAC40` selects an explicit
or next name, then calls `85F290` at `3AADBF` with the current group in
ECX and name in RDX. That lower-level request sets the pending flag and
bypasses the full scene and fade wrapper. Prefer the full wrapper for map changes.
`ScenePosSystem` and `SceneStateSystem` resolve to registration records
`AF27E → FC2590` and `AF33E → FC27C0`. Neither is a player transform or
the current phase object.

Each phase record is `{int32 group, uint32 hash, char name[32]}`, stride
`28`. The current getters are `7A7000 → 746010` and `12F890` (+8).
`14C5B0` computes the phase hash. No need to manufacture it.

| RVA | Storage | Evidence |
|---|---|---|
| F64A9C | phase state u32 | jump table 862B10, predicate 85E3A0 accepts 0 or 2 |
| F64AA0 | current record | 86274E..86277D commits group, hash and both name halves |
| F64AC8 | previous record | 86273C..862768 snapshots prior current |
| F64AF0 | staged scene | 85F23C..85F26E, promoted and cleared at 862840..8628AD |
| F64B18 | requested record | 85F296..85F2D0, consumed at 862736 |
| 13ECE98 | request pending u32 | set by 85F2C6, checked and cleared at 8625B6..8625C8 |
| 13ECEA8 | phase object pointer | set at 862633, released and cleared at 862CAF..862CB4 |
| 102A368 | scene state u32 | 75FDF0 dispatches 0 setup, 1 normal, 2 fade/change, 3 teardown callback, 4 exit |
| 102A36C | scene fade ID i32 | 7616E8 / 761713 stores it, 75FE52 polls it |

State 2 of the **phase** machine compares current and requested records at
`86293C`. State 0 can have no active phase. The companion checks for scene
state 1, phase state 2, matching current and requested group and name, and a
non-null phase object. A player, a gameplay group and a completed fade are
also required for `in_gameplay`. Named jumps wait for the requested group
and subphase on 20 distinct simulation frames. On the stock build,
`phase_pending` remained 1 during stable gameplay, including both ends of a
pinned Desert Center sample. Record this word for diagnosis. Requiring
zero would block real gameplay. `85E320` additionally checks phase resources
before progress. `ResourceControlAction.isLoading` is registered at `B1C73`
and compares its own +20 to `6825C6AE` at `342570`. It cannot establish
global streaming or collision readiness.

## Destinations from the installed game

The factory dispatch table `F64B50` has 15 entries of stride 10 hex, with
group at +0 and constructor pointer at +8. The search at `8625ED..86261D`
covers `100 200 300 400 E01 E03 F00 F10 F30 F31 F40 F50 F60 FA0 FFF`.
FFF is also the fallback. The first four constructors are `856F70`, `857000`,
`857090`, `857120`. Matching strings with prefixes like `p200_` alone would
not verify group membership.

I read the CPK UTF tables, decompressed CRILAYLA in memory, followed DAT
member indices and decoded the BXM trees. `data002.cpk` contains
`core/coreph.dat/PhaseInfo.bxm`, `ph1/p100.dat` and `phf/pf00.dat`.
`data012.cpk` contains `ph2/p200.dat` and `ph3/p300.dat`.
`data100.cpk` contains `ph4/p400.dat`. The respective `pNNN_sub.bxm`
files have 71, 84, 110 and 18 entries for groups 100 through 400. All their
names also occur in PhaseInfo. The asset `pf20` exists but F20 has no
dedicated entry in the dispatch table above.

The following entries have `isRestartPoint=YES` in the subphase files.
Indices are zero-based XML child indices, never engine arguments. PlayerPos
is the authored four-number string. Do not copy its fourth number into W or
treat the coordinates as verified ground. Scripted events and route state can
change the spawn.

| Area or story context | Group | Index | Exact subphase | PlayerPos |
|---|---:|---:|---|---|
| Amusement Park | 0x100 | 46 | `70_AB_Amusement_Park` | 316.05 0.33 346.13 126.76 |
| City Ruins center after collapse | 0x200 | 0 | `00_AB_Ruined_City` | -3 5 343 80 |
| City Ruins crater area, 9S | 0x300 | 47 | `150_CD_Ruined_City_9S` | 117.029877 -67.675865 350.16922 85.88 |
| Desert | 0x100 | 36 | `51_AB_MainDesert` | -596.9 -0.11 -218.43 -128.43 |
| Desert housing | 0x100 | 38 | `52_AB_Danchi_Haikyo` | -420.3 -3.4 -657.1 110 |
| Flooded City | 0x200 | 25 | `80_30_AB_Submerge_City` | 483 -66.26 636 30 |
| Forest Kingdom | 0x200 | 11 | `60_05_AB_Forest_Castle` | 164.01 13.19 -319.23 75 |
| Forest castle | 0x200 | 16 | `60_10_AB_Forest_Castle_Castle` | 832.38 -21.32 -223 155 |
| Pascal’s Village | 0x100 | 60 | `80_00_AB_Pascal_Village` | 430 10.87 -35 130 |
| Resistance Camp | 0x200 | 48 | `130_00_A_Resistance_Camp` | 276.6 9.48 654 120 |
| Abandoned Factory | 0x100 | 15 | `00_85_A_RobotM_Pro_2ndArea` | -553.56 38.39 367.42 180 |
| Bunker | 0x300 | 15 | `30_00_CD_Bunker_2B` | -70 142 0.4 90 |

**Desert Center on build 26534214.** A jump via restart 36 settled in
group 256 with subphase CRC32 `3575822199`, which matches restart 38
(`52_AB_Danchi_Haikyo`). The catalog requests that phase directly and
retains the original desert player and camera coordinates. The stock
companion confirmed the pin and rendered view at both sample endpoints.
CRC32 serves only as a bounded diagnostic. Arrival compares the full name.

The crater-floor association uses negative Y and the city story context.
`p200 / 00_AB_Ruined_City` explicitly describes the immediate aftermath of
the collapse. The center access point also occurs at the same coordinates
in r100 and r200. The factory, bunker and forest names describe scripted
sequences. The game marks `p200 / 70_AB_Resistance_Camp` unused, so the
table uses a different camp record.

### Travel IDs and calling contract

The initializer `109EE0..10A0CA` hashes 27 names into `13FD4A0` using
`28EE00`. Lookup `86FD90(const char*)` returns the **one-based** index or
-1. The first 22 keys in order are

```
 1 ft_BK     2 ft_RC     3 ft_CC    4 ft_CRb   5 ft_CS    6 ft_DC
 7 ft_DI     8 ft_DO     9 ft_DD   10 ft_AP   11 ft_AP_C 12 ft_AP_T2
13 ft_AP_T  14 ft_PV    15 ft_FC   16 ft_FC2  17 ft_FC3  18 ft_RME
19 ft_RMI2  20 ft_RMI   21 ft_SC   22 ft_AS
```

The remaining entries are `re_tower_start`, `re_tower_cathedral`,
`re_tower_library`, `re_tower_elevator`, `re_SC_2Bdie`. This is a mixed
lookup table. Its indices are **not** arguments to FastTravel.travel.

I read the zlib-compressed `rNNN_hap.z` layouts in stage DAT files. These
are object positions rounded to two decimals, useful for identifying landmarks.
They are unsafe as automatic teleport coordinates because the terminal itself
occupies the location.

| Stage | Key | Landmark | Object XYZ |
|---|---|---|---|
| r100, r200 | ft_CC | City Ruins central area | -9.81, 1.58, 327.41 |
| r110 | ft_RC | Resistance Camp | 243.29, 9.46, 671.59 |
| r120 | ft_RME | Factory entrance | -441.76, -19.42, 621.07 |
| r130 | ft_AP | Amusement Park | 665.11, 13.37, 373.62 |
| r150 | ft_DC | Desert camp | -177.61, 11.80, 22.33 |
| r150 | ft_DI | Desert interior | -1014.42, -4.64, -549.46 |
| r160 | ft_FC | Forest | 223.13, -0.54, -461.08 |
| r160 | ft_FC2 | Castle approach | 836.99, -21.33, -213.41 |
| r160 | ft_FC3 | Throne room approach | 1002.92, 10.77, -381.58 |
| r170 | ft_SC | Flooded City | 469.01, -62.48, 634.01 |
| r200 | ft_AS | Alien ship below the city | 202.51, -105.59, 343.41 |

`ft_PV` occurs in `r140_90c8d5b7_grp.pak` and p200 HAP, consistent with
Pascal's Village. `ft_BK` is used in the Bunker context and explicitly
special-cased at `35897F`. Neither has a verified physical terminal coordinate
here. I could not verify a separate crater key. Do not infer one from `ft_CRb`.

* `B05BF..B05CD` installs FastTravel vtable `C26E28` on direct object
  `FC0130`. Export registrations `B1434/B1443` and `B15B4/B15C3` bind
  travel to `358860` and enableTransporter to `324CB0`. Both return bool
  in AL. RCX is the object, RDX points to a HashedString wrapper containing
  an interned entry pointer. Enable also reads R8B. Do not enable destinations
  automatically, as this can alter progression.
* The concrete travel caller `605010..605049` gets byte length, hashes via
  `28EE30(text,length)`, then calls `150E70(pool,hash,text,length)` with
  pool `F8C4E0`, storing RAX in a stack slot. It passes the **slot address**
  in RDX. `762967..7629A7` does the same for enable with `ft_RC`.
  `28EE00` is the NUL-terminated hash wrapper. The caller releases its owned
  reference after the call. `150C60(&slot)` performs the corresponding locked
  decrement, cleanup and clear. No raw C string or naked hash in RDX.
* Travel checks [this+8] against `2B17FE28` and `4B7B6E51`, otherwise
  returns false. It retains the string at +70 through `1506A0`, normally sets
  +58 to 5 and returns true at `358993`. The later path `358B82..358BA7`
  submits a group/name via `761460`. Acceptance alone cannot confirm arrival.

## Controlled player and relocation

`7C4F50()` returns a nullable behavior pointer in RAX. The engine itself
calls this at `763904`. Global `12505DC` is a **32-bit handle** set at
`7C40C8..7C40CF` next to the PLAYER binding. `7450A0` copies four bytes.
`745F20` checks index (handle >> 8) & FFFF against `1029850`, uses the
table pointer at `1029860` with 16-byte stride, checks the upper 24 handle
bits and rejects entity flags +2C & 3. `3085C0 → 385F10` follows entity
+60, then checks the behavior type through vtable +18 against `1010D18`.
Pl0000 RTTI descriptor `FA5098`, locator `DEA4E0`, vtable `C61628`,
installed at `46018C`, slot +18 = `4269A0`. Require this exact vtable for
the first implementation. Reacquire on every tick and across character swaps.
The camera's tracked object at +370 may differ from the controlled player.

| Player offset | Observed use |
|---|---|
| +50 | World XYZ and a fourth float. 4F0FD5..4F0FE9 copies 16 bytes via 263F80 |
| +90 | Rotation vector on ordinary upright path. +94 is Y rotation, paired with +C0 at 430CFB..430D0A. Nonzero X/Z uses a separate basis path at 4F1119 |
| +C0, +100 | Basis and inverse, built via 263E50 → 262CF0 and 2641D0 → 269A00 |
| +670 | Action code. D3 returns early at 4F0FCB |
| +1470, +1490 | Motion step and local velocity. 4A0DC1 subtracts a vertical term from +1494, 4A0E1B..4A0E4E transforms by +C0, scales by +1470 and adds to world position |
| +10680, +178A0, +17890 | Additional position copies synchronized by 4F1215 and 4F0FEE..4F100C |

`Pl0000.setPosResetHap` and `setPosRotResetHap` registrations at
`E5953 / E59D3` lead to `4F16B0 / 4F1720`. Use RCX = validated player,
RDX = pointer to four floats and, for the latter, R8 = pointer to four rotation
floats. Pass separate 16-byte buffers. The first wrapper constructs
(0,0,0,1) for rotation, so it can change facing. The second can preserve
upright facing by supplying the sampled rotation. Both invoke `4F0FA0`
with zero in R9D and a zero fifth float. The code synchronizes position copies,
invokes virtual +208 and +8, clears motion XYZ at `4F1246`, resets history
at `4F1280` and visits subobjects +18C0 and +1790 at `4F1469..4F1498`.
This establishes a much broader reset than a raw position write. It supplies
no verified floor probe, streaming barrier or guarantee against falling.
Restrict relocation to validated walkable points in the loaded room. Retain
the sampled position W. Verify the following ticks and abandon unstable samples.

### Benchmark stabilization

The simulation hook accepts `stabilize` with a required boolean `enabled`.
`pin_player` defaults to true. Missing `pos` or `rot_y` captures the corresponding
component on that tick. Supply only a verified pose in the loaded room. The
pin belongs to the current player handle and phase. A transition, fade, player
change, teleport, warp or fast travel releases it. The hook checks the
`4F0FB5` comparison of action +670 with D3 and the branch at `4F0FCB` to
`4F1697`, plus the velocity destination at `4F1246` and copy call at `4F1251`.
It preserves the fourth lanes on small corrections and reserves the full
pose reset for displacement greater than 0.35 world units.

The stock EXE does not establish a safe global enemy or partner freeze.

* `B11B4` loads handler `357CE0` for `EnemyGenerator.stopSpawn`
  (`B11C3 → C28930`). Its entire body is `C6 81 D2 03 00 00 01 C3`,
  writing one byte at **that generator's** +3D2 and returning.
* EmBase vtable `C79D78`, slot +650, points to `58C560`. The branch at
  `58C624` tests `[1029B84] & 4000` and can return zero via `590384`.
  Other checks at `58C634..58C66A` include masks on `1029B00` and `1029B04`
  and can write `40000000` at actor +5F28 via `59037A`. These branches do
  not establish spawn suppression or isolation from animation and rendering.
* `760CB7` can skip the entire ordinary simulation call at `760EDF`.
  `763A0B..763A17` tests bit 9 of `1029BBC` and can skip camera processing.

### Enemy behavior control

Only `--hold-enemies` enables the extra DevBench site on Linux NVIDIA.
`stabilized` reports the controlled player pin only. The Forest Kingdom
restart remains susceptible to the scripted ambush. Neither the castle
restart nor a terminal's occupied position is verified replacement ground.

The worker selected by `4E476D` processes the effective object category.
The equality branch at `4A03D3` reaches `4A0478` only for `20000`. The
companion checks the bytes of that path and substitutes a single 10-byte
TEST with a five-byte NOP and near CALL to a leaf. With no active request,
the leaf tests the original simulation word. With a held pin it counts the
decision and returns ZF clear. The original JNZ at `4A0482` then selects
`4A0415` and the engine writes 1 to the current behavior's `+69C` and
continues the worker loop. Both paths overwrite RAX before its next use.
The companion never sets or clears either native flag or retains any actor
pointer. It releases its own request on unpin, failed pin, travel, phase
change or loss of the controlled player. See the [interval checks](scene-quality.md#controlling-enemy-behavior).

## Camera and the pre-matrix call

The direct object at `1020BB0` is constructed at `101CC4 → 723F80`.
`723FE0` loads vtable `CA7978` (RTTI type descriptor `FACC30`, locator
`DFC2E0`). Its +10 slot at `CA7988` contains the relocated address of
`721DF0`. `7252AE..7252E0` performs this virtual call. Script registration
is separate from camera dispatch. CameraAction, CameraTargetAction and
CameraFovy names at `C35A90 / C358C0 / C35F28` map to registrations
`B9CBE / BA07E / B9E3E`, vtables `C40B60 / C40A98 / C41160`, and +48
handlers `39DF50 / 39E3A0 / 39DFC0`. The latter two reach camera setters
`728D30 / 728D10` via `39E51C / 39E0CE`. Those setters manipulate
interpolation parameters.

| Relative to camera | Type and evidence |
|---|---|
| +10, +20, +30 | Final eye, target and up, 16 bytes each. Constructor 184040 initializes origin, forward Z and up Y. 184190 passes these addresses to 27AB20 |
| +40, +44, +48 | Pitch, yaw, roll in radians. 184475..1844DA uses target minus eye, pitch from Y and horizontal length, yaw from negated X and Z. Roll store 1845B1 |
| +50 | Distance, Euclidean length stored at 184639 |
| +60 | Pointer to matrix block M. Pass **address of this slot** as RCX to matrix helpers |
| +F0, +100, +120 | Source eye, target and up before final adjustments at 73E372..73E519 |
| +130, +134, +138 | Twist input, derived source distance, source vertical FoV. See 743C52, 73E414, 73E361 |

| Relative to M | Type and evidence |
|---|---|
| +00, +40, +80, +C0 | 4×4 float view, projection, combined, inverse view. 27AB8E calls 2632E0, 27AB9D calls 269A00, 27AC76 calls 26A9A0 and stores at +80 |
| +200 | Previous combined matrix copied conditionally from +80 at 27AB4D..27AB81 |
| +260, +264 | Viewport width, height in logical units |
| +268, +26C, +270, +274 | Float near, far, aspect, vertical FoV in radians. 27AD30 initializes them. 27ABAF multiplies FoV by 0.5 before trig. The initial 3F5F66F3 is approximately 50 degrees |
| +280, +284 | Dword updated marker and projection dirty flag. 27ABA2 tests +284 and 27AC5D clears it |

**Recommended camera interception.** On the regular branch `725314` calls
`73DC40`. It applies source FoV via `27ADE0`, includes offsets at
`73E46D..73E502`, writes the final pose via `1842A0`, then calls `743C10`.
That routine adjusts up, calls `1842C0` at `743CE6`, then executes
`mov edx,1 / mov rcx,rbx / mov r8d,edx / call 184190`. Intercept this last
call at `743CF6`, checking all 16 bytes at `743CEB` and the callee.
`184190` also has an initialization caller at `740B25` that should pass
through unchanged. The earlier virtual update alone misses later camera offsets.

For an active lock, require the exact camera address, vtable, a valid M, and
the expected execution context. Write a complete finite pose with nonzero
look vector and nonparallel up, preserving the fourth lanes. Recompute angles
and distance through `184440(camera)` and apply FoV through
`27ADE0(&camera->matrices, fovRadians)` in RCX and XMM1. This updates M+274
and marks M+284 dirty. Forward the original flags and call the original
commit exactly once. `1841B3 → 27AB20` then builds the matrices. Do not edit
view or projection after this call.

Sample a fixed initial pose once. Evaluate still, orbit360, pan_lr or
run_forward from the same baseline and a simulation timestamp, reusing that
pose for all commits at that timestamp. Do not integrate motion per commit
or feed the game's swaying camera back into the script. Other callers include
`7226C6`, `73AE0F` and the tail transfers at `73D807 / 73D897`. Some
frames skip camera work entirely. This is a verified **pre-matrix** site.
No GPU-capture evidence establishes zero residual sway, the final GPU upload
site or coverage of every cutscene, alternate camera and post-process.

## Fades, title and readiness

`FadeAction.fadeIn / fadeOut / fadeKill` register at `C16D3 / C1753 / C17D3`
with handlers `385420 / 385590 / 385500`. The common fade submitter is
`18EDB0 → 18E640`. Scene change uses ID -6 and tag `C32988` (“Scene Fade”)
at `7616B8..7616E1`. Read the current ID from `102A36C` and handle -1
as no assigned scene fade. `18EF70(id)` returns 1 for absent or elapsed
fades when initialized, 0 while elapsed < duration. The scene itself polls
this at `75FE58`. `18EEC0(id)` checks additional state, elapsed and flags.
A completed fade can still cover the screen.

There is no single verified composite alpha global. `F82590` gates the
manager and `F82660` holds the list head pointer. Node +0 is a fade pointer,
+8 the signed ID and +18 the next pointer. The draw path `18EC8C..18ECC7`
uses `t = duration > 0 ? elapsed / duration : 1`, interpolating start RGBA
at +10 to end RGBA at +20. Alpha is lane 3, at +1C and +2C. Elapsed is +34,
duration +38. The update clamps elapsed at `18EB3A`. These nodes can be
removed. The engine uses synchronization at `F82560` when enabled. Prefer
the engine predicates and never traverse or retain list nodes asynchronously.

**Title prompt and menu.** The title factory `857270` for group F00 installs
vtable `CEA2C8`. `862D60` dispatches +20 to `85A740`, which passes
phase object +138 to `950460`. Require a live pointer from `13ECEA8`,
matching vtable, object +8 = F00 and current group F00. `pf00_sub.bxm`
contains SIGNIN and START. The START comparison occurs at `85A755..85A764`.
Use the following input-handling branches as candidate readiness tests.

* Controller +0 = 2 and +4 = 6, controller +20 points to a menu with dword
  +88 = 2. `95057F → 990DC0`, jump table `991040`, branch `990EBC`
  polls input then plays `core_game_start` and advances to step 7.
* Controller +0 = 3 and +4 = 2 with non-null menu. `95058C → 99E360`,
  table `99ED60`, branch `99E62C` processes cursor movement and confirmation.
  Selection is at controller +2C. Do not assume a fixed entry index.

**Gameplay.** In addition to settled state, require a known playable group,
the expected subphase and a validated player. `7CD5C0` is an additional
engine gate. It rejects bit 0 of byte `1029B83`, requires scene state 1
and `85E3A0`, conditionally polls fade IDs -2, -3, -5 and applies special
Fxx checks. It is insufficient alone. For a conservative live simulation
signal observe entry to `763450`. `760CB7..760EDF` routes around it for
`[1029B10] & 2000`, nonzero `12504CC`, `[1029B00] & 80000018` or
`[1029B04] & 40000000`. These are branch conditions, not individually named
menu flags. Require stable samples over several updates, time out on stalls
and report unknown during transitions. Input acceptance under overlays and
universal pause-menu detection remain unverified.

## Display and anti-aliasing

| Source | Meaning |
|---|---|
| 14222A0, 14222A4 | Selected width and height in dwords, read at 7725B4 / 7725C8 and 7CC5A3 / 7CC5AD |
| 14222B8, 10C545C | Selected AA enum and SMAA dword. 7CC4FB..7CC52A compares enum to 3 |
| 177F530 | Device pointer slot. Device +3C/+40 are active base width/height, +80 a float scale, +C0 active AA index |
| 24D090 / 24D0C0 | Width/height accessors. CL = 0 returns base dimensions, CL nonzero multiplies by scale and truncates. Both return zero without a device |
| 24D0F0 | Active AA getter. Check device first |
| 177F600 / 177F604 | Aspect-adjusted logical grid from 24A62C..24A65A, anchored at 1600 wide or 900 high |

`7CC56B..7CC589` maps settings 0,1,2,3,4 to device indices 3,2,1,0,0.
The sample table `DB1A20` contains 1,2,4,8,16 and is traversed by
`25891F..2589B8` for support checks and indexed at `25BBF4`. Thus the
nominal settings are 8×, 4×, 2× MSAA, SMAA, off. Read the SMAA dword to
distinguish the last two. Per-target sample counts and final swapchain extent
still require renderer telemetry.

`7CC5A3..7CC5E3` constructs a six-word mode record and calls `24D2F0`.
It queues a change via device +2B8. The record is width, height, float from
`24D110`, AA index, mode and a final flag. NVR's `bridge/src/screen.s`
saves the requested output dimensions, can substitute a smaller input pair
while calling the original and restores the pair afterward. It can also
force AA 4 and SMAA 0. Report selected, active and logical dimensions separately.
Do not place companion hooks on the screen-menu patches in `bridge/menu.py`.

## Runtime acceptance still required

1. On a disposable environment, log signatures, object identities, thread IDs
   and per-tick ordering first. Run with all overrides disabled.
2. Trace SIGNIN, title prompt, title menu, loading, player swap, pause,
   unpause and scene exit. Confirm gates with actual input and presentation.
3. Validate one compatible scene request with a timeout. Observe requested,
   current, fade and player state through completion before any relocation.
4. Test a known walkable point. Check subsequent position and local velocity
   for settling. Compare fixed-pose view and projection matrices across ticks,
   then verify the rendered scene and alternate camera paths separately.
