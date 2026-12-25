"""Parse cumulative DXVK and NVR 3.1 reports without summing repeated snapshots."""
from collections import defaultdict
from pathlib import Path
import re

PAIR = re.compile(r"([\w.-]+)\s*=\s*((?:0x)?[0-9a-f]+(?:/\d+)*)(?!\w)", re.I)
GROUPS = {
    "UI distortion": "distortion", "shadow filter": "shadowFilter", "cascade-strip": "cascadeStrip",
    "compact fog": "compactFog", "keep-layout": "keepLayout", "resolve stats": "resolve",
    "cascade": "cascade", "post": "post", "depth": "depth", "particles": "particles",
    "bilateral": "bilateral", "velocity": "velocity", "contour": "contour", "volume": "volume",
    "coverage": "coverage", "bloomOpt": "bloomOpt", "distance": "distance", "filter": "filter",
    "twin": "twin", "wind": "wind", "r26": "r26",
}
POSITIONAL = (
    (r"NVR probe writers (\d+) readers (\d+) variants (\d+) attenuation (\d+) fallbacks (\d+)",
     ("probeWriters", "probeReaders", "probeVariants", "probeAttenuation", "probeFallbacks")),
    (r"NieR compute changed (\d+), fallback (\d+)", ("computeChanged", "computeFallback")),
    (r"NieR per-pixel shading: (\d+) pipelines changed, (\d+) fallbacks", ("perPixelChanged", "perPixelFallbacks")),
)
REPORT = ("aoV3", "bloomOpt ", "coverage programs", "UI distortion ", "shadow filter ",
          "cascade ", "cascade-strip ", "ao=", "post ", "volume ", "contour ",
          "bilateral ", "velocity ", "particles ", "depth frames")
STANDALONE = re.compile(r"\b(?:c2Coarse|shadowSlice|shadowSeamless|seedOnce|seedExt|windQuery|wind frame|"
                        r"windReject|cascade|aoV3|joinRel|r26|post|motionDiscard|bloomOpt|clearFolds)\w*\s*=", re.I)


def _camel(name):
    parts = re.split("[_.-]", name)
    return parts[0] + "".join(p[:1].upper()+p[1:] for p in parts[1:])


def _name(group, key):
    if key == "m_nierFrame":
        return "frame"
    key = _camel(key)
    if (not group or key.startswith(group) or key in
            ("frame", "motionDiscard", "projectedShadowDraws", "contourFast")):
        return key
    return group + key[:1].upper() + key[1:]


def _parse(line):
    for pattern, keys in POSITIONAL:
        if m := re.search(pattern, line):
            return "", dict(zip(keys, map(int, m.groups())))
    if m := re.search(r"NVR R26 mask (\d+) (active|rejected)", line):
        return "", {"r26Mask": int(m[1]), "r26"+m[2].capitalize(): 1}
    if m := re.search(r"NVR probe (reader|writer) prepared, (\d+) paired pipelines", line):
        return "", {"probe"+m[1].capitalize()+"Pipelines": int(m[2])}
    prefix = re.search(r"\b(?:NVR|NieR)\s+", line)
    if not prefix and not STANDALONE.search(line):
        return "", {}
    text = line[prefix.end():] if prefix else re.sub(r"^.*?\b(?:info|warn|debug):\s*", "", line)
    group = next((name for token, name in GROUPS.items() if text.startswith(token+" ")), "")
    out = {}
    if m := re.search(r"\b(?:frame|twin) (\d+)\b", text):
        out["frame"] = int(m[1])
    for key, raw in PAIR.findall(text):
        name = _name(group, key)
        values = [int(x, 16 if name == "aoV3RejectMask" or x.startswith("0x")
                      or re.search("[a-f]", x, re.I) else 10) for x in raw.split("/")]
        if name == "depthIndexed" and len(values) == 3:
            out.update(zip(("depthRigid", "depthInstanced", "depthSkinned"), values))
            out[name] = sum(values)
        elif name == "redirected" and len(values) == 3:
            out.update(zip(("redirectedCommit", "redirectedAccept", "redirectedStart"), values))
        elif name == "shadows" and len(values) == 2:
            out["shadowDirect"], out["shadowDraws"] = values
        elif len(values) == 2 and re.fullmatch(r"(?:post)?[rR]\d+", name):
            name = "postR"+name[1:] if name.startswith("r") else name
            out[name+"Draws"], out[name+"Fallback"] = values
        else:
            out[name] = values[0]
    return text, out


def parse_counters(lines):
    """Parse text or a line iterable. Unframed final totals stay session-only.

    The depth line ends each renderer report. C2 publishes on dispatch 1 and
    multiples of 600 plus teardown. Wind/seed snapshots follow the corresponding
    shadowSeamless frame line in DXVK, or use their own 600-frame cadence.
    """
    if isinstance(lines, str):
        lines = lines.splitlines()
    totals, pending = {}, {}
    points = defaultdict(dict)
    inferred = defaultdict(set)
    cadence = defaultdict(int)
    last_frame = 0
    for line in lines:
        text, values = _parse(line)
        if not values:
            continue
        frame = values.pop("frame", None)
        totals.update(values)
        if text.startswith(REPORT) and frame is None:
            pending.update(values)
            if "depthFrames" in values:
                frame = values["depthFrames"]
                points[frame].update(pending)
                pending = {}
            continue
        implicit = False
        if frame is None:
            if "shadowSliceFrames" in values:
                frame = values["shadowSliceFrames"]
                implicit = True
            elif "c2CoarseDispatches" in values:
                frame = values["c2CoarseDispatches"]
                implicit = True
            elif "windQueryIssued" in values or "seedOnceSkipped" in values:
                key = "wind" if "windQueryIssued" in values else "seed"
                cadence[key] = max(cadence[key]+600, last_frame//600*600)
                frame = cadence[key]
                implicit = True
        else:
            last_frame = max(frame, last_frame)
        if frame is not None:
            points[frame].update(values)
            if implicit:
                inferred[frame].update(values)
    return {"totals": totals, "snapshots": [
        {"frame": f, "counters": points[f], "inferred": sorted(inferred[f])} for f in sorted(points)]}


def _gauge(key):
    return key.endswith(("Mask", "Mode", "Role", "Active", "Dispatch")) or key in {
        "motionDiscard", "ao", "contourFast", "drFast", "r26Rejected"}


def counter_delta(before, after):
    """Subtract cumulative counters. Preserve masks, enabled flags and resets."""
    return {k: v if _gauge(k) or v < before.get(k, 0) else v-before.get(k, 0)
            for k, v in after.items()}


def activation_rates(counters):
    """Fractions in [0,1]. For flag-only features, report binary activation."""
    c = counters
    rates = {}
    def ratio(feature, hits, total):
        if total:
            rates[feature] = min(1., hits/total)
    for feature, hit, fallback in (
        ("c2Coarse", "c2CoarseDispatches", "c2CoarseFallbacks"),
        ("coverage", "coveragePrograms", "coverageFallback"),
        ("distortion", "distortionPrograms", "distortionFallback"),
        ("particles", "particlesPrograms", "particlesFailures"),
        ("depth", "depthPrograms", "depthFailures"),
        ("perPixel", "perPixelChanged", "perPixelFallbacks"),
        ("compute", "computeChanged", "computeFallback"),
        *((f"postR{i}", f"postR{i}Draws", f"postR{i}Fallback") for i in (13, 14, 16, 50)),
    ):
        if hit in c and fallback in c:
            ratio(feature, c[hit], c[hit]+c[fallback])
    for feature, hit, denominator in (
        ("shadowSeamless", "shadowSeamlessHits", "shadowDirect"),
        ("windQuery", "windIndirectUsed", "windQueryIssued"),
        ("joinRel", "joinRelJoined", "joinRelHeld"),
        ("shadowSlice", "shadowSliceC2Hits", "shadowSliceFrames"),
        ("shadowSliceC3", "shadowSliceC3Hits", "shadowSliceFrames"),
    ):
        if hit in c:
            ratio(feature, c[hit], c.get(denominator))
    if "cascadeC4Draws" in c:
        ratio("cascadeC4", c["cascadeC4Draws"], c["cascadeC4Draws"]+c.get("cascadeSafe9Draws", 0)+c.get("cascadeBaseDraws", 0))
    ao = c.get("aoV3Lin4Hits", 0)+c.get("aoV3R16FullHits", 0)
    ratio("aoV3", ao, ao+c.get("aoV3Fallbacks", 0))
    for feature, key in (("seedOnce", "seedOnceSkipped"), ("seedExt", "seedExtHits"),
                         ("bloomOpt", "bloomOptPrograms"), ("motionDiscard", "motionDiscard"), ("r26", "r26Active")):
        if key in c:
            rates[feature] = float(bool(c[key]))
    return rates


def _rates(values):
    active = activation_rates(values)
    # Only paired hit/fallback counters have a meaningful complement. An
    # enabled setting or an observed first use has no measured failure rate.
    paired = {"c2Coarse", "coverage", "distortion", "particles", "depth", "perPixel",
              "compute", "aoV3", "postR13", "postR14", "postR16", "postR50"}
    return {"activation_rates": active,
            "fallback_rates": {k: 1-v for k, v in active.items() if k in paired}}


def collect_counters(dxvk_log=None, stderr_log=None, locations=None):
    """Combine paths. Locations map names to (start_frame, end_frame] windows.

    Difference only readings within the same window. No interpolation across
    zones or assignment of unframed shutdown counters to the last location.
    """
    totals, points, inferred = {}, defaultdict(dict), defaultdict(set)
    for path in (dxvk_log, stderr_log):
        if path is None:
            continue
        with Path(path).open(encoding="utf-8", errors="replace") as stream:
            doc = parse_counters(stream)
        totals.update(doc["totals"])
        for snap in doc["snapshots"]:
            points[snap["frame"]].update(snap["counters"])
            inferred[snap["frame"]].update(snap["inferred"])
    snapshots = [{"frame": f, "counters": points[f], "inferred": sorted(inferred[f])} for f in sorted(points)]
    zones = {}
    for location, (start, end) in (locations or {}).items():
        if end <= start:
            raise ValueError(f"Empty frame range for {location}")
        values, bounds = {}, {}
        last = {}
        for snap in snapshots:
            frame = snap["frame"]
            if not start <= frame <= end:
                continue
            for key, value in snap["counters"].items():
                if key in last or start == 0:
                    previous, baseline = last.get(key, (0, 0))
                    delta = counter_delta({key: previous}, {key: value})[key]
                    values[key] = delta if _gauge(key) else values.get(key, 0)+delta
                    bounds[key] = [bounds.get(key, [baseline])[0], frame]
                last[key] = (value, frame)
        zones[location] = dict(counters=values, sampled_frames=bounds, **_rates(values))
    return dict(totals=totals, snapshots=snapshots, locations=zones, **_rates(totals))
