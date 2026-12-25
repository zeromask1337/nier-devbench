"""Versioned location catalog. Unknown coordinates are null, never guessed."""
from dataclasses import dataclass, fields
import json
import math
from pathlib import Path
import re

CATALOG = Path(__file__).resolve().parents[1] / "config/locations.json"
Vec3 = tuple[float, float, float]


@dataclass(frozen=True)
class LocationSpec:
    id: str
    name: str
    zone: str
    phase_group: int | None
    subphase: str | None
    transporter_id: str | int | None
    player_pos: Vec3 | None
    player_rot_y: float | None
    camera_eye: Vec3 | None
    camera_target: Vec3 | None
    camera_up: Vec3 | None
    camera_fov: float | None
    motion_presets: tuple[str, ...]
    bottleneck_notes: str
    verified: bool
    fallback_method: str

    @classmethod
    def from_dict(cls, row):
        if not isinstance(row, dict) or set(row) != {f.name for f in fields(cls)}:
            raise ValueError("Missing or unexpected location field")
        row = dict(row)
        for key in ("id", "name", "zone", "bottleneck_notes", "fallback_method"):
            if not isinstance(row[key], str) or not row[key].strip():
                raise ValueError(f"Expected nonempty {key}")
        if not re.fullmatch(r"[a-z][a-z0-9_]*", row["id"]) or type(row["verified"]) is not bool:
            raise ValueError("Invalid id or verified flag")
        if row["phase_group"] is not None and (type(row["phase_group"]) is not int or row["phase_group"] < 0):
            raise ValueError("Invalid phase_group")
        tid = row["transporter_id"]
        if tid is not None and not ((type(tid) is int and tid >= 0) or (isinstance(tid, str) and tid.strip())):
            raise ValueError("Invalid transporter_id")

        if row["subphase"] is not None and (not isinstance(row["subphase"], str) or not row["subphase"].strip()):
            raise ValueError("Invalid subphase")

        def number(x):
            return type(x) in (float, int) and math.isfinite(x)

        for key in ("player_pos", "camera_eye", "camera_target", "camera_up"):
            value = row[key]
            if value is not None:
                if not isinstance(value, list) or len(value) != 3 or not all(map(number, value)):
                    raise ValueError(f"Invalid {key}")
                row[key] = tuple(value)
        for key in ("player_rot_y", "camera_fov"):
            if row[key] is not None and not number(row[key]):
                raise ValueError(f"Invalid {key}")
        if row["camera_fov"] is not None and not 0 < row["camera_fov"] < 180:
            raise ValueError("Invalid camera FOV")
        if row["camera_up"] == (0, 0, 0) or (row["camera_eye"] is not None and
                                             row["camera_eye"] == row["camera_target"]):
            raise ValueError("Degenerate camera")
        presets = row["motion_presets"]
        if not isinstance(presets, list) or not all(isinstance(s, str) and s.strip() for s in presets):
            raise ValueError("Invalid motion presets")
        row["motion_presets"] = tuple(presets)
        if row["verified"] and any(v is None for k, v in row.items() if k != "transporter_id"):
            raise ValueError("Verified locations require phase, player and camera data")
        return cls(**row)


def load_locations(path=CATALOG) -> dict[str, LocationSpec]:
    doc = json.loads(Path(path).read_text(encoding="utf-8"))
    if (not isinstance(doc, dict) or type(doc.get("schema_version")) is not int
            or doc["schema_version"] != 1 or not isinstance(doc.get("locations"), list)
            or not doc["locations"]):
        raise ValueError("Expected nonempty location catalog schema version 1")
    result = {}
    for row in doc["locations"]:
        spec = LocationSpec.from_dict(row)
        if spec.id in result:
            raise ValueError(f"Duplicate location {spec.id}")
        result[spec.id] = spec
    return result


def get_location(location_id, path=CATALOG):
    return load_locations(path)[location_id]
