"""Read DevBench bursts. Durations are GPU microseconds, wall times are monotonic.

Frame IDs are the layer's recording intervals between presents. Whole-frame time
is the span of the recorded work, including internal gaps. Parallel queue work
can overlap. Individual draw timings are nested and never added to scope times.
"""
from collections import defaultdict
import csv
import json
from math import ceil
from pathlib import Path
from statistics import fmean, median

BUCKETS = ("R07", "R08/DR", "R09", "R10", "R11", "X1", "C1", "C2",
           "R12-R16_AO", "R17-R25_Skin", "R26", "R27", "R29", "R32_Motion",
           "R32_Effects", "R34-R49_Bloom", "R50", "R53", "Barriers", "Gaps", "Other")
AO, SKIN, BLOOM = "R12-R16_AO", "R17-R25_Skin", "R34-R49_Bloom"
MOTION, EFFECTS = "R32_Motion", "R32_Effects"
# Unique prefixes in NVR 3.1's pinned input and output programs.
SIGNATURES = {
    "dd5056e91c4218f5": "C1", "df04fc17f8153ed2": "C1",
    "2ffe48ef18902d8b": "C2", "667b293724a978aa": "C2", "08d956739516948b": "C2",
    "4e3982d0c3fbefbc": "R07", "8315bb9ae1e13d7a": "R09", "da9a75f911df0312": "R09",
    "2952dda34e38a08c": "R10", "80db319b9ae3a997": "R10", "40b17179e6dffc32": "R11",
    "1a8b62f77edaf12a": AO, "31c2b4b694a5b7e0": AO, "ec66121ba2e038f2": AO,
    "3840c96c2e5566c0": AO, "7713bf84f7d4e1ad": MOTION,
    "4eb59fc8159f01e0": BLOOM, "91e538ddbc11b9a8": "R50", "18ffda2fe450b7c6": "R50",
}


def _csv(path):
    with Path(path).open(newline="", encoding="utf-8") as file:
        for row in csv.DictReader(file):
            if None in row or None in row.values():
                raise ValueError(f"Incomplete row in {path}")
            for key, value in row.items():
                if key == "op" or key.endswith(("_sha", "_fnv", "_match")):
                    continue
                row[key] = (float if key.endswith(("_ms", "_us")) or key == "min_sample_shading"
                            else int)(value or 0)
            yield row


def read_frames(path, first_frame=0, count=None):
    """Read a PID-specific CSV, tolerating an unflushed final line in a live log."""
    rows = []
    with Path(path).open(encoding="utf-8") as file:
        for row in csv.DictReader(line for line in file if line.endswith("\n")):
            frame = int(row["frame"])
            if frame < first_frame:
                continue
            if count is not None and frame >= first_frame + count:
                break
            rows.append({k: float(v) if k.endswith("_ms") else int(v) for k, v in row.items()})
    return rows


def load_profile(prof_dir, tag=None):
    """Accept (directory, tag), a returned .done path, or a .meta.json path."""
    root = Path(prof_dir)
    if tag is None:
        tag, root = root.name.removesuffix(".done").removesuffix(".meta.json"), root.parent

    def path(ext):
        return root / f"{tag}.{ext}"

    meta = json.loads(path("meta.json").read_text())
    events = list(_csv(path("events.csv")))
    shaders = list(_csv(path("shaders.csv")))
    frame_path = root / f"frames-{meta.get('pid')}.csv"
    frames = read_frames(frame_path, meta.get("first_frame", 0), meta["frames"]) if frame_path.exists() else []
    return dict(meta=meta, events=events, shaders=shaders, frames=frames,
                audit=json.loads(path("audit.json").read_text()))


def _signature(use):
    if use.get("fs_match") == "probe_reader":
        return "R26"
    return SIGNATURES.get((use.get("fs_sha") or use.get("cs_sha") or "")[:16])


def _motion_draw(use):
    # NVR replaces the fragment module, but retains the full-screen quad VS.
    # Only use the draw-0 fallback in an already identified R32 scope.
    return (_signature(use) == MOTION or
            (use.get("first_draw") == 0 and use.get("vertices") == 4
             and use.get("vs_sha", "").startswith("47b85acb649db203")))


def classify_pass(event, shaders=(), *, extent=(2560, 1440), previous=None, ordinal=0):
    """Prefer shader anchors over ordinals. NVR folds clears and elides resolves."""
    op = event["op"]
    fmt, samples = event.get("format", 0), event.get("samples", 0)
    w, h = event.get("w", 0), event.get("h", 0)
    full = (w, h) == extent
    if op == "barrier":
        return "Barriers"
    if op == "resolve":
        if fmt == 37 or event.get("x") == 16:
            return "X1"
        if fmt == 100:
            return "R08/DR"
        if fmt == 122 and previous == SKIN:
            return SKIN
        return "Other"
    if op == "gap":
        return "Gaps"
    hints = {_signature(s) for s in shaders if s.get("draws") or s.get("dispatches")}
    for hint in (MOTION, "R26", "R07", "R09", "R10", "R11", AO, "R50", BLOOM, "C1", "C2"):
        if hint in hints:
            return hint
    if op.startswith("dispatch"):
        dims = event.get("x"), event.get("y"), event.get("z")
        for sx, sy, name in ((32, 30, "C1"), (32, 18, "C2"), (64, 36, "C2")):
            if dims == (ceil(extent[0]/sx), ceil(extent[1]/sy), 1):
                return name
        return "Other"
    if op != "render":
        return "Other"
    d = event.get("depth_format")
    draws = event.get("draws", 0)
    if not draws and not event.get("resolve"):
        return "Other"
    if (w, h) == (2048, 2048) and (d == 126 or fmt in (0, 100)):
        return "R09"
    if full and (fmt == 100 or (not fmt and d == 129)):
        return "R07" if draws > 1 or (d == 129 and not event.get("resolve")) else "R08/DR"
    if fmt == 37 and full and (previous in ("R09", "R10") or samples > 1):
        return "R11" if previous == "R10" or (samples > 1 and not draws) else "R10"
    if fmt == 9 and previous not in (MOTION, EFFECTS, BLOOM, "R50"):
        return AO
    if fmt == 122:
        if previous in (MOTION, EFFECTS, BLOOM) and not full:
            return BLOOM
        if previous == BLOOM and full:
            return "R50"
        if previous in ("C2", AO, SKIN) and (event.get("colors", 1) > 1 or not full or draws <= 10):
            return SKIN
        if full and draws > 10 and previous not in ("R26", "R27", "R29", MOTION, EFFECTS, "R50"):
            return "R26"
        if previous == "R26":
            return "R27"
        if previous == "R27":
            return "R29"
        if full and previous == "R29" and any(_motion_draw(s) for s in shaders):
            return MOTION
        if full and previous in ("R29", MOTION, EFFECTS):
            return EFFECTS
    if full and fmt in (37, 43, 44, 50, 64) and samples == 1:
        return "R53"
    # Fallback for an unmodified, complete stock sequence only.
    if ordinal:
        if 12 <= ordinal <= 16:
            return AO
        if 17 <= ordinal <= 25:
            return SKIN
        if 34 <= ordinal <= 49:
            return BLOOM
        return {7: "R07", 8: "R08/DR", 9: "R09", 10: "R10", 11: "R11",
                26: "R26", 27: "R27", 29: "R29", 32: EFFECTS, 50: "R50", 53: "R53"}.get(ordinal, "Other")
    return "Other"


def _stats(values, unit):
    ordered = sorted(values)
    if not ordered:
        return {}
    def percentile(p):
        pos = (len(ordered) - 1) * p
        lo = int(pos)
        return ordered[lo] + (ordered[ceil(pos)] - ordered[lo]) * (pos - lo)
    return {f"{key}_{unit}": val for key, val in (
        ("mean", fmean(ordered)), ("median", median(ordered)),
        ("p95", percentile(.95)), ("p99", percentile(.99)))}


def _weights(uses, children, by_event, duration):
    """Measured draw costs where available, count-weighted residual otherwise."""
    measured = defaultdict(float)
    counts = defaultdict(int)
    for child in children:
        if child.get("available", 1):
            for row in by_event[child["event"]]:
                measured[row["pipeline"]] += child["gpu_us"]
                counts[row["pipeline"]] += row["draws"]
    total = sum(measured.values())
    if total > duration:
        measured = {k: v * duration / total for k, v in measured.items()}
    active = [(use, use.get("draws", 0) + use.get("dispatches", 0)) for use in uses]
    active = [(u, n) for u, n in active if n]
    remaining = sum(max(0, n-counts[u["pipeline"]]) for u, n in active)
    denominator = remaining or sum(n for u, n in active)
    for use, count in active:
        pid = use["pipeline"]
        weight = max(0, count-counts[pid]) if remaining else count
        cost = measured.get(pid, 0) + max(0., duration-total)*weight/denominator
        yield use, cost, "draw" if counts[pid] == count else ("scope" if len(active) == 1 else "estimated")


def analyze_profile(prof_dir, tag=None):
    data = prof_dir if isinstance(prof_dir, dict) else load_profile(prof_dir, tag)
    meta, audit = data["meta"], data["audit"]
    by_event, children, work = defaultdict(list), defaultdict(list), defaultdict(list)
    for use in data["shaders"]:
        by_event[use["event"]].append(use)
    for event in data["events"]:
        if event.get("parent"):
            children[event["parent"]].append(event)
        elif event.get("available", 1):
            work[event["frame"]].append(event)
    first, count = meta.get("first_frame", min(work, default=0)), meta["frames"]
    if count <= 0:
        raise ValueError("Burst contains no frames")
    extent = {f["frame"]: (f["swap_w"], f["swap_h"]) for f in data.get("frames", [])}
    samples, programs = [], {}
    for frame in range(first, first + count):
        events = work[frame]
        times = dict.fromkeys(BUCKETS, 0.)
        screen = extent.get(frame, (2560, 1440))
        scene = next(((e["w"], e["h"]) for e in events if e["op"] == "render"
                      and e.get("depth_format") == 129 and e.get("depth_samples", 0) > 1
                      and e.get("format") in (0, 100) and e.get("w")), screen)
        previous, ordinal, barriers = None, 0, 0
        spans = []
        render_starts = []
        anchor = events[0].get("start_tick", 0) if events else 0
        for e in events:
            if e["op"] == "render":
                ordinal += 1
            uses = by_event[e["event"]]
            bucket = classify_pass(e, uses, extent=scene, previous=previous,
                                   ordinal=ordinal if meta.get("stock_order") else 0)
            if bucket not in ("Other", "Barriers", "Gaps"):
                previous = bucket
            us = e["gpu_us"]
            barriers += e.get("barriers", int(e["op"] == "barrier"))
            if "start_tick" in e:
                modulus = 1 << e.get("bits", 64)
                ticks = (e["start_tick"] - anchor + modulus//2) % modulus - modulus//2
                start = ticks * meta["period_ns"]/1000
                spans.append((start, start+us, e["op"]))
                if e["op"] in ("render", "dispatch"):
                    render_starts.append(start)
            costs = list(_weights(uses, children[e["event"]], by_event, us))
            if not costs:
                times[bucket] += us
            for use, cost, method in costs:
                label = bucket
                if bucket == MOTION and not _motion_draw(use):
                    label = EFFECTS
                times[label] += cost
                key = (label, use["pipeline"], method)
                if key not in programs:
                    programs[key] = {**use, "gpu_us": 0., "pass_tag": label, "attribution": method,
                                     "draws": 0, "dispatches": 0, "indexed": 0, "vertices": 0, "indices": 0}
                    programs[key].pop("event", None)
                    programs[key].pop("frame", None)
                    programs[key].pop("first_draw", None)
                row = programs[key]
                row["gpu_us"] += cost
                for field in ("draws", "dispatches", "indexed", "vertices", "indices"):
                    row[field] += use.get(field, 0)
        if spans:
            # Exclude separate async-upload copy/barrier command buffers that executed
            # > 1 ms before the frame's main graphics/compute pass sequence.
            first_main = min(render_starts) if render_starts else min(s[0] for s in spans)
            main_spans = sorted((a, b) for a, b, op in spans
                                if op in ("render", "dispatch") or a >= first_main - 1000.)
            if not main_spans:
                main_spans = sorted((a, b) for a, b, _ in spans)
            end = main_spans[0][0]
            active_end = end
            for a, b in main_spans:
                gap = max(0., a - end)
                if gap <= 1500.:
                    times["Gaps"] += gap
                end = max(b, end)
                active_end = max(active_end, b)
            whole = sum(times.values())
        else:
            whole = sum(times.values())
        samples.append(dict(frame=frame, passes_us=times, barriers=barriers, gpu_ms=whole/1000,
                            non_r32_gpu_ms=max(0., whole-times[MOTION]-times[EFFECTS])/1000))
    missing = meta.get("missing")
    complete = (missing == 0 and not meta.get("result") and not meta.get("skipped")
                and count == meta.get("requested_frames", count) and all(work[r["frame"]] for r in samples)
                and meta.get("queries", len(data["events"])*2) == len(data["events"])*2
                and all(e.get("available", 1) for e in data["events"]))
    gpu = _stats([s["gpu_ms"] for s in samples], "ms")
    non = _stats([s["non_r32_gpu_ms"] for s in samples], "ms")
    return dict(meta=meta, frames=count, per_frame=samples, shaders=list(programs.values()),
                passes={k: _stats([s["passes_us"][k] for s in samples], "us") for k in BUCKETS},
                gpu_ms=gpu["mean_ms"], non_r32_gpu_ms=non["mean_ms"], whole_frame=gpu, non_r32=non,
                barriers_per_frame=fmean(s["barriers"] for s in samples), missing=missing,
                zero_residual_ticks=missing == 0, valid=complete, audit=audit,
                sample_shading_ok=complete and audit.get("sample_shading_draws") == 0 and not audit.get("unknown_draws"))
