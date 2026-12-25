"""Static NVR eligibility and per-zone shader cost estimates.

Coverage means that NVR knows a module. Runtime state, device feature and
pipeline guards can still reject it. Use nvr_counters for actual activations.
"""
from collections import defaultdict
from pathlib import Path
import re

from .profiler import AO, BLOOM, EFFECTS, SIGNATURES, analyze_profile

DEFAULT_SOURCE = Path("/home/flippy/Projects/nier-vulkan-renderer")
SHA = re.compile(r"(?<![0-9a-f])[0-9a-f]{64}(?![0-9a-f])", re.I)
FNV = re.compile(r"0x([0-9a-f]{16})(?:ull|ul|llu)?\b", re.I)
# File, optimization and pass names are kept separate from the identifiers.
HINTS = {
    "material": ("opaque depth", "R07"), "coverage": ("shadow cutout", "R09"),
    "distortion": ("UI distortion", "R53"), "particles": ("particle culling", EFFECTS),
    "ao": ("AO blur and upsample", AO), "post": ("depth AO", AO),
    "contour": ("contour and LUT reuse", "R50"), "bloom": ("adaptive bloom", BLOOM),
    "shaders": ("per-pixel shading", "R26"), "r26": ("compact material reader", "R26"),
    "packing": ("compact probe reader", "R26"), "scan": ("short loop", "C2"),
    "point_words": ("point light writer", "C1"), "tile_words": ("tiled probes", "C2"),
    "compute": ("compute replacement", "C2"), "motion": ("screen pass", "R32_Effects"),
}


def _entry(relative, sha="", line=""):
    stem = relative.stem
    name, hint = HINTS.get(stem, (stem, "Other"))
    hint = SIGNATURES.get(sha[:16], hint)
    if stem == "motion":
        match = re.search(r"\b(\w+)\s*=\s*\"", line)
        name = match[1] if match else "fog composite"
        if name == "shadowVS":
            hint = "R10"
        if name == "screenVS":
            hint = "Other"
    if stem == "compute" and hint == "C1":
        name = "point light writer"
    if stem == "r26" and (rank := re.search(r'"\s*,\s*(\d+)', line)):
        name += f" {rank[1]}"
    return dict(component="nier" if relative.parts[0] == "bridge" else "nvr",
                optimization_name=name, file=str(relative), pass_hint=hint)


class NvrCoverageCatalog(dict):
    """SHA-256 mapping plus separate FNV and structural matcher namespaces."""

    def __init__(self, source=DEFAULT_SOURCE):
        super().__init__()
        self.source = Path(source)
        self.fingerprints = {}
        self.structural = {}
        self.outputs = {}
        self.references = defaultdict(list)
        self.replay_only = set()
        run_sh = self.source / "tests/run.sh"
        if run_sh.is_file():
            for digest, name in re.findall(r"([0-9a-f]{64})\s+(\S+\.spv)", run_sh.read_text(encoding="utf-8"), re.I):
                hint = "R32_Motion" if "motion" in name else "R10" if "cascade" in name else BLOOM if "bloom" in name else "C2" if "tiles" in name else "Other"
                self.outputs[digest.lower()] = dict(component="nvr-output", optimization_name=name, file="tests/run.sh", pass_hint=hint)
        for sub in ("src", "bridge/shading/src"):
            root = self.source/sub
            if not root.is_dir():
                raise FileNotFoundError(root)
            for path in sorted(root.rglob("*")):
                if path.suffix not in (".hpp", ".cpp", ".h", ".inc", ".json"):
                    continue
                relative = path.relative_to(self.source)
                body = path.read_text(encoding="utf-8")
                if path.name == "shaders.inc":
                    self.fingerprints.update((fnv.lower(), _entry(relative)) for fnv in FNV.findall(body))
                if path.name == "packing.hpp" and "readers(" in body:
                    self.structural["probe_reader"] = _entry(relative)
                if path.name == "distortion.hpp" and "idOperand" in body:
                    for stage in ("vs", "fs"):
                        self.structural["distortion_"+stage] = _entry(relative)
                replay = False
                for line in body.splitlines():
                    if line.strip() == "#ifdef NVR_REPLAY":
                        replay = True
                    elif line.startswith(("#endif", "#else")):
                        replay = False
                    for digest in SHA.findall(line):
                        sha = digest.lower()
                        meta = _entry(relative, sha, line)
                        if replay:
                            self.replay_only.add(sha)
                        self.references[sha].append(meta)
                        self.setdefault(sha, meta)

    @classmethod
    def scan(cls, source=DEFAULT_SOURCE):
        return cls(source)

    def match(self, sha, fnv="", matcher=""):
        key = sha.lower()
        if key in self and key not in self.replay_only:
            return self[key]
        if key in self.outputs:
            return self.outputs[key]
        return self.fingerprints.get(fnv.lower().removeprefix("0x")) or self.structural.get(matcher)


def _costs(profile):
    if not isinstance(profile, dict) or "events" in profile:
        profile = analyze_profile(profile)
    for row in profile["shaders"]:
        if "sha256" in row:
            yield row
            continue
        stages = [s for s in ("vs", "fs", "cs") if row.get(s+"_sha")]
        for stage in stages:
            yield dict(sha256=row[stage+"_sha"], stage=stage, fnv=row.get(stage+"_fnv", ""),
                       matcher=row.get(stage+"_match", ""), gpu_us=row["gpu_us"]/len(stages),
                       pass_tag=row["pass_tag"], draws=row.get("draws", 0), dispatches=row.get("dispatches", 0),
                       estimated=len(stages) > 1 or row.get("attribution") == "estimated")


def _rank(rows, zones):
    result = []
    for row in rows.values():
        if row["covered"]:
            continue
        locations = sorted(zones[row["sha256"]])
        specific = len(locations) == 1
        result.append({**row, "zones": locations, "zone_specific": specific,
                       "coverage": "Uncovered · zone-specific" if specific else "Uncovered"})
    return sorted(result, key=lambda row: (-row["gpu_us"], -row["draws"]-row["dispatches"], row["sha256"]))


def analyze_coverage(profiles, catalog=None):
    """Map zone names to profiles, .done paths or lists of repeated bursts.

    Pipeline time is split evenly across its known stages to conserve total
    GPU time. A stage share is an estimate, even with precise draw timestamps.
    """
    if catalog is None:
        catalog = NvrCoverageCatalog()
    zones = defaultdict(set)
    combined, local = {}, {}
    for location, source in profiles.items():
        dest = local[location] = {}
        for profile in source if isinstance(source, (tuple, list)) else (source,):
            for row in _costs(profile):
                sha = row["sha256"].lower()
                if not SHA.fullmatch(sha):
                    raise ValueError(f"Invalid shader SHA-256 {sha!r}")
                zones[sha].add(location)
                match = catalog.match(sha, row.get("fnv", ""), row.get("matcher", ""))
                for target in (dest, combined):
                    item = target.setdefault(sha, dict(sha256=sha, stage=row.get("stage", ""),
                        covered=False, gpu_us=0., draws=0, dispatches=0, estimated=False, passes={}))
                    if match:
                        item.update(covered=True, match=match)
                    for key in ("draws", "dispatches", "gpu_us"):
                        item[key] += row.get(key, 0)
                    item["estimated"] |= row.get("estimated", False)
                    tag = row.get("pass_tag", "Other")
                    item["passes"][tag] = item["passes"].get(tag, 0.) + row.get("gpu_us", 0)
                    item["pass_tag"] = max(item["passes"], key=item["passes"].get)

    def summary(rows):
        result = {"uncovered_hotspots": _rank(rows, zones)}
        for name, flag in (("covered", True), ("uncovered", False)):
            selected = [r for r in rows.values() if r["covered"] == flag]
            result[name+"_shaders"] = len(selected)
            result[name+"_gpu_us"] = sum(r["gpu_us"] for r in selected)
        return result

    return {**summary(combined), "locations": {zone: summary(rows) for zone, rows in local.items()},
            "attribution": "Draw-weighted scope or measured draw time, divided equally among known stages",
            "catalog_sha256": len(catalog), "catalog_fnv64": len(catalog.fingerprints)}
