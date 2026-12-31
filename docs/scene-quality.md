# Scene quality for timed benchmarks

A pinned player can still be surrounded by moving enemies. The companion
accepts a request to freeze enemies and reports `enemy_ai_frozen=false`.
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

**The shipped catalog has no confirmed quiet locations yet.** Forest Kingdom
declares `combat_free: false`. The other locations leave this field unknown.
With the current companion, these views all fail the strict check. Use the
default for exploration. Set `combat_free: true` only after independently
verifying a quiet checkpoint under repeat visits. A stable pose alone
cannot establish that. A future confirmed AI freeze at an unclassified
location would also satisfy the actor check. A known ambush always fails.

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
