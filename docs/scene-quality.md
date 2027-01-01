# Scene quality for timed benchmarks

A pinned player can still be surrounded by moving enemies. Normal runs
leave their behavior alone. Use `--hold-enemies` on Linux NVIDIA to
suppress their behavior updates while the player is pinned.
Forest Kingdom's restart can trigger a scripted ambush. Keep it in a
separate **stress run** with its own output directory and report its results
separately from quiet views. Keep slow visits as well as fast ones.

## Preparing a sample

Before teleporting or pinning, DevBench checks the requested phase group,
subphase, gameplay status and fade. A camera lock may be acknowledged a
few ticks before the new pose reaches the main camera. Preparation waits
for the still view to match the requested eye, target and up vector within
0.01 and the requested vertical field of view within 0.05 degrees. Loading
or a stale pose restarts the consecutive frame count. Timed snapshots
include the raw `phase_pending` word when available. It can stay set in
normal gameplay.

## Choosing a policy

By default, DevBench keeps every measured row accepted by the GPU guard.
It prints the tag and reasons for each flagged row on stderr. A run with
any flagged rows is exploratory. Its automatic A/B/B/A comparison includes
those rows. Check `scene_quality.comparable` in the summary before using a
comparison. Treat older reports that omit scene information as unverified.

Use `--strict-scene` with `sweep` or `abba` to enforce the check. This policy
requires FPS windows, so it cannot be combined with `--profile-only`.
The phase log accounts for the two state observations as `scene_before`
and `scene_after` outside sampling and presentation readback. For example,
these previews show the catalog status without launching the game.

```sh
"$DB" sweep --build stock --locations forest_kingdom --dry-run
"$DB" abba --a stock --b live-v31 --blocks 1 --locations abandoned_factory \
  --motion still,orbit360 --strict-scene --dry-run
```

The preview includes `strict_scene` and a `catalog_combat_free` map. Strict
plans reject known combat risks and disabled stabilization before launch.
A preview cannot check the companion's actual response. If runtime checks
fail, DevBench finishes the planned sessions and cleanup, writes the rows
and reasons to `summary.json`, withholds the automatic comparison and exits
with an error. It never retries a scene based on its FPS.

**The catalog makes no unconditional claim of quiet gameplay.** Forest
Kingdom declares `combat_free: false`. The other benchmark locations leave
this field unknown. A known ambush always fails strict preflight, including
with the hold enabled. Keep such scenes as separate stress cases.

## Controlling enemy behavior

Use identical settings on both arms. For example, with staged builds A and B
and an unused output path, run

```bash
"$DB" abba --a "$A" --b "$B" --hold-enemies --strict-scene \
  --locations amusement_park,city_ruins_center,flooded_city,desert_center,abandoned_factory \
  --motion still,orbit360 --blocks 2 --seconds 6 --warmup 15 --profile --out "$OUT"
```

The [companion](re-offsets.md#enemy-behavior-control) only installs the
extra site for an explicit request. The initial reply reports a pin and
its `enemy_hold_since` tick. At that point `enemy_ai_frozen` is false.
Only a held run sends `freeze_enemies: true`. The current request is
recorded in `scene.requested.freeze_enemies`. Older summaries could
request a freeze even when the companion had no hold capability. For
this reason `compare` uses the nonzero pin epoch to distinguish held
windows. A mix is exploratory and fails `compare --strict`.

Preparation requires six consecutive gameplay ticks with a stop decision.
Both boundary observations must show the same pin epoch, progressing
`enemy_hold_blocked` counts and a run of `enemy_hold_ticks` that advanced
by exactly the frame delta. A missed tick, native pause or simulation veto
breaks continuity. The final state is refreshed past the first publication
seen at the end of timing. A boolean alone cannot prove coverage.

This exercises the engine's enemy stop branch. It changes the workload.
Keep active gameplay, held gameplay and combat stress results separate.
The gate neither stops scripted spawns nor fixes time of day, particles,
cloth, HUD animations or worker scheduling. Test matching poses and compare
per-view changes as well as aggregate FPS. An empty view without any
observed enemy callbacks cannot certify the control.

## Inspecting a row

Each timed `results[]` row carries a `scene` object for the accepted timing
attempt. Warm-up, profiler bursts and screenshots prepare their own poses
and cannot overwrite it. VVL preserves its camera-only setup and records
that no pin was requested. The run-level `scene_quality` object records
`strict`, `comparable` and `flagged_rows`. Treat a missing verdict in older
runs as unknown.

| Field in `scene` | Meaning |
| --- | --- |
| `comparable`, `reasons` | Boolean result and machine-readable failure codes. An empty list means the checks passed. |
| `combat_free` | Catalog claim, with `null` for an unclassified location. No combat detection is inferred from frame rate. |
| `requested` | Catalog phase, player and starting camera pose, requested motion, duration and actor controls. Vectors contain `x`, `y`, `z`. |
| `stabilize` | `command_supported` is false for an explicit legacy rejection and null for no request. `stabilized` and `enemy_ai_frozen` record the actual reply. |
| `motion_locked`, `motion_mode` | The camera motion acknowledgement. |
| `before`, `after` | State before starting motion and after the FPS and CPU interval, before waiting for the frame log. Missing or malformed fields are null. A failed read adds a `read_error` category. |

The companion receives no scene checks inside the timed interval. The
checks require a confirmed player pin, consistent AI replies and state,
active gameplay, matching phase and subphase, and advancing frame and
camera commit counters. Missing evidence, a lost pin or a changed AI flag
fails the check. An unfrozen AI is acceptable only on a confirmed quiet
checkpoint. For example, `catalog_combat_risk` marks a known stress scene,
`combat_unknown` marks unverified combat control, and `after_unpinned`
indicates a lost player pin at the end of the window.

Both endpoints must match the player's catalog position within 0.05 world
units and yaw within 0.02 radians across angle wrap. The camera must be
locked, start at the still pose and report the requested mode afterward.
The geometric checks allow 0.01 units of error in position, path and up
vector and 0.05 degrees of FOV error.

| Motion | Expected final camera geometry |
| --- | --- |
| `still` | Eye and target remain at the catalog pose. |
| `orbit360` | The target stays fixed. The eye follows a horizontal circle of radius four around it. |
| `pan_lr` | The eye stays fixed. The target rotates by up to one radian at a fixed horizontal distance. |
| `run_forward` | Eye and target translate together up to six units along the horizontal look direction. The player stays pinned. |

Moving scripts preserve eye and target heights. The last committed pose
can be at a different point in the cycle when read back. These endpoint
checks cannot prove that the entire path ran, rule out transient changes
between reads or guarantee identical enemies, particles or animations.
