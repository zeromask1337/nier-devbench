"""Offline run reports. Measurements may be bundled in summary.json or split by location."""

import base64
from collections import defaultdict
from html import escape
import json
import math
from pathlib import Path
from statistics import mean, median

PASSES = ("R07", "R08/DR", "R09", "R10", "C2", "AO", "R26", "R32", "Bloom", "Other")
COLORS = ("#81aaff", "#b698ff", "#ff9eb7", "#ffbc78", "#f7e28e", "#86d9a7",
          "#32c4bc", "#69cbfb", "#c5d782", "#66758f")
FEATURES = ("c2Coarse", "shadowSlice", "shadowSeamless", "seedOnce", "windQuery",
            "cascadeC4", "aoV3", "bloomOpt", "motionDiscard")
EMPTY = '<p class="empty">No measurements recorded</p>'


def _e(value) -> str:
    return escape(str(value))


def _fmt(value, spec=".2f", unit="") -> str:
    return "—" if value is None else format(value, spec) + unit


def _num(value):
    if isinstance(value, (float, int)) and math.isfinite(value):
        return value
    return None


def _avg(values):
    values = [v for v in values if v is not None]
    return mean(values) if values else None


def _pass_times(sample: dict) -> dict:
    times = defaultdict(float)
    profile = sample.get("profile") or {}
    if not isinstance(profile, dict):
        profile = {}
    passes = (sample.get("passes_us") or profile.get("passes") or sample.get("gpu_passes")
              or sample.get("passes") or {})
    if not isinstance(passes, dict):
        return {}
    for key, value in passes.items():
        us = _num(value.get("mean_us")) if isinstance(value, dict) else _num(value)
        if us is None:
            continue
        key = {"R08": "R08/DR", "R12-R16_AO": "AO", "R34-R49_Bloom": "Bloom"}.get(key, key)
        if key.startswith("R32"):
            key = "R32"
        times[key if key in PASSES else "Other"] += us
    return dict(times)


def _records(doc: dict, fallback: str):
    """Expand paired stock/nvr rows, or single-build sweep records."""
    rows = doc.get("results") or doc.get("locations") or [doc]
    if isinstance(rows, dict):
        rows = [dict(row, location=loc) for loc, row in rows.items() if isinstance(row, dict)]
    if not isinstance(rows, list):
        return
    for row in rows:
        if not isinstance(row, dict):
            continue
        zone = row.get("location") or row.get("id") or doc.get("location") or fallback
        if isinstance(zone, dict):
            zone = zone.get("id", fallback)
        motion = str(row.get("motion", doc.get("motion", "still")))
        for key, build in (("stock", "Stock"), ("nvr", "NVR 3.1"), ("live-v31", "NVR 3.1"),
                           ("a", "Stock"), ("b", "NVR 3.1")):
            data = row.get(key)
            if isinstance(data, dict):
                yield (str(zone), motion, build), data
            elif f"{key}_fps" in row:
                yield (str(zone), motion, build), {"fps": row[f"{key}_fps"],
                                                  "p99_ms": row.get(f"{key}_p99_ms")}
        if any(k in row for k in ("fps", "mean_fps", "passes_us", "profile", "activation_rates", "gpu_passes", "passes")):
            name = row.get("build", doc.get("build", "live-v31"))
            label = {"stock": "Stock", "live-v31": "NVR 3.1", "nvr": "NVR 3.1"}.get(
                str(name).lower(), str(name))
            yield (str(zone), motion, label), row


def _aggregate(records: list[dict]) -> dict:
    """Pool repeated windows, weighting FPS by measured duration when supplied."""
    fps, p99, passes, rates = [], [], [], []
    for row in records:
        rate = _num(row.get("fps", row.get("mean_fps")))
        if rate is not None:
            fps.append((rate, _num(row.get("seconds")) or 1))
        p99.append(_num(row.get("p99_ms")))
        if times := _pass_times(row):
            passes.append(times)
        if row.get("activation_rates"):
            rates.append(row["activation_rates"])
    return {
        "fps": sum(r * t for r, t in fps) / sum(t for _, t in fps) if fps else None,
        "seconds": sum(t for _, t in fps),
        "p99": _avg(p99),
        "passes": {k: mean(p.get(k, 0) for p in passes) for k in PASSES} if passes else {},
        "rates": {k: _avg(_num(r.get(k)) for r in rates) for k in set().union(*rates)},
    }


def _legend(names, colors):
    return '<div class="legend">' + "".join(
        f'<span><i style="background:{color}"></i>{_e(name)}</span>'
        for name, color in zip(names, colors)) + '</div>'


def _chart(rows: dict, builds: tuple, gpu=False) -> str:
    """SVG grouped FPS bars or absolute stacked GPU time, sharing a zero baseline."""
    bars = []
    for (zone, motion, build), row in rows.items():
        values = row["passes"] if gpu else {build: row["fps"]}
        if values and all(v is not None for v in values.values()):
            bars.append((zone, motion, build, values))
    if not bars:
        return EMPTY
    names, colors = (PASSES, COLORS) if gpu else (builds, ("#84aaff", "#61e3c2", *COLORS[1:]))
    palette = {name: colors[i % len(colors)] for i, name in enumerate(names)}
    scale = 520 / (max(sum(values.values()) for *_, values in bars) or 1)
    height = len(bars) * 36 + 16
    unit = "µs" if gpu else "FPS"
    chart = [_legend(names, palette.values()), '<div class="scroll">',
             f'<svg role="img" aria-label="Per-location {unit}" viewBox="0 0 1060 {height}">']
    for i, (zone, motion, build, values) in enumerate(bars):
        y = 27 + i * 36
        x = 420
        label = f"{zone.replace('_', ' ')}  /  {motion}"
        total = sum(values.values())
        chart.append(f'<g><title>{_e(label)} · {_e(build)} · {total:.2f} {unit}</title>'
                     f'<text x="10" y="{y}">{_e(label)}</text>'
                     f'<text x="402" y="{y}" text-anchor="end">{_e(Path(build).name[:14])}</text>'
                     f'<rect x="{x}" y="{y-13}" width="520" height="16" fill="#222e41"/>')
        for key, value in values.items():
            if value <= 0:
                continue
            width = value * scale
            chart.append(f'<rect x="{x:.2f}" y="{y-13}" width="{width:.2f}" height="16" '
                         f'fill="{palette[key]}"><title>{_e(key)} · {value:.2f} {unit}</title></rect>')
            x += width
        chart.append(f'<text x="1050" y="{y}" text-anchor="end">{total:,.2f} {unit}</text></g>')
    return "".join(chart) + "</svg></div>"


def _table(headers, body):
    if not body:
        return EMPTY
    headings = "".join(f"<th>{_e(key)}</th>" for key in headers)
    return (f'<div class="scroll"><table><thead><tr>{headings}</tr></thead>'
            f'<tbody>{"".join(body)}</tbody></table></div>')


def _matrix(rows):
    extra = sorted(set().union(*(row["rates"] for row in rows.values())) - set(FEATURES))
    features = (*FEATURES, *extra)
    body = []
    for (zone, motion, build), row in rows.items():
        rates = row["rates"]
        if not rates:
            continue
        cells = []
        for feature in features:
            value = rates.get(feature)
            if value is None:
                cells.append("<td>—</td>")
                continue
            rate = value if value <= 1 else value / 100
            cells.append(f'<td style="background:rgba(35,180,146,{.45 * rate:.3f})">{rate:.1%}</td>')
        body.append(f'<tr><th>{_e(zone)} · {_e(motion)}</th>{"".join(cells)}</tr>')
    return _table(("Location", *features), body)


def _hotspots(shaders: list[dict]) -> str:
    body = []
    for i, row in enumerate(sorted(shaders, key=lambda r: r.get("gpu_us", 0), reverse=True), 1):
        zones = row.get("zones", row.get("locations", []))
        if isinstance(zones, list):
            zones = ", ".join(map(str, zones))
        status = row.get("coverage", "Covered" if row.get("covered") else "Uncovered")
        body.append(f'<tr><td>{i:02}</td><td><code>{_e(row.get("sha256", "—"))}</code></td>'
                    f'<td>{_e(zones)}</td><td>{_e(row.get("pass_tag", row.get("pass", "—")))}</td>'
                    f'<td>{_fmt(_num(row.get("gpu_us")))}</td><td>{_e(row.get("draws", "—"))}</td>'
                    f'<td>{_e(status)}</td></tr>')
    return _table(("#", "SHA-256", "Zones", "Pass", "GPU µs", "Draws", "NVR coverage"), body)


def _environment(audit: dict) -> str:
    """Condense accepted GPU windows, retaining all evidence in a disclosure below."""
    windows = audit.get("gpu_guard")
    if not isinstance(windows, list):
        return ""
    body = []
    for window in windows:
        attempts = window.get("attempts", [])
        if not attempts:
            continue
        last = attempts[-1]
        checks = [last.get("pre", {}), *last.get("samples", []), last.get("post", {})]
        samples = [check["sample"] for check in checks if check.get("sample")]
        if not samples:
            continue
        def clock(key):
            values = [sample[key] for sample in samples if key in sample]
            return f"{min(values)}–{max(values)}" if values else "—"
        p0 = all(s.get("pstate") in (0, "P0") for s in samples)
        clear = all(s.get("throttle_mask") == 0 for s in samples)
        name = window.get("tag", window.get("profile", "—"))
        body.append(f'<tr><td>{_e(name)}</td><td>{len(attempts)}</td>'
                    f'<td>{_e(clock("core_mhz"))}</td><td>{_e(clock("mem_mhz"))}</td>'
                    f'<td>{"Yes" if p0 else "Unverified"}</td><td>{"Clear" if clear else "Check"}</td>'
                    f'<td>{"Passed" if last.get("ok") else "Rejected"}</td></tr>')
    return _table(("Window", "Attempts", "Core MHz", "Memory MHz", "P0", "Throttling", "Gate"), body) if body else ""


def _gallery(root: Path, comparisons: list) -> str:
    content = []
    embedded = set()
    for folder, comp in comparisons:
        title = comp.get("location", folder.name)
        psnr = "∞" if comp.get("rmse_rgb") == 0 else _fmt(comp.get("psnr_db"), ".2f", " dB")
        figures = []
        for item in [comp.get("comparison_strip"), *comp.get("crops", [])]:
            filename = item.get("path") if isinstance(item, dict) else item
            if not filename:
                continue
            path = (folder / filename).resolve()
            if not path.is_relative_to(root) or not path.is_file() or path.suffix.lower() != ".png":
                figures.append(f'<p>Unavailable image · {_e(filename)}</p>')
                continue
            if path in embedded:
                continue
            embedded.add(path)
            encoded = base64.b64encode(path.read_bytes()).decode("ascii")
            label = path.stem.replace("_", " ")
            if isinstance(item, dict) and "x" in item and "y" in item:
                label += f' · 2× at ({item["x"]}, {item["y"]})'
            figures.append(f'<figure><figcaption>{_e(label)}</figcaption>'
                           f'<img loading="lazy" alt="{_e(title)} {_e(label)}" '
                           f'src="data:image/png;base64,{encoded}"></figure>')
        if not figures and comp.get("crops"):
            continue
        warning = ' · Unexpected resolution' if comp.get("resolution_ok") is False else ''
        content.append(f'<details open><summary>{_e(title)}{warning} '
                       f'<b>MAE {_fmt(comp.get("mae_rgb"), ".4f")}</b>'
                       f'<b>Max delta {_e(comp.get("max_delta", "—"))}</b>'
                       f'<b>PSNR {psnr}</b></summary>{"".join(figures)}</details>')
    return "".join(content) or EMPTY


def _cards(rows, summary, errors, uncovered, builds):
    ratios = defaultdict(list)
    a, b, p99, savings = [], [], [], []
    baseline, candidate = builds[:2]
    for (zone, motion, build), stock in rows.items():
        nvr = rows.get((zone, motion, candidate))
        if build != baseline or not nvr:
            continue
        if stock["fps"] and nvr["fps"] is not None:
            a.append((stock["fps"], stock["seconds"]))
            b.append((nvr["fps"], nvr["seconds"]))
            ratios[zone.lower().replace(" ", "_")].append(100 * (nvr["fps"] / stock["fps"] - 1))
        if stock["p99"] is not None and nvr["p99"] is not None:
            p99.append(nvr["p99"] - stock["p99"])
        if stock["passes"] and nvr["passes"]:
            savings.append(sum(stock["passes"].values()) - sum(nvr["passes"].values()))
    def pooled_fps(series):
        return sum(fps * seconds for fps, seconds in series) / sum(seconds for _, seconds in series)
    pooled = summary.get("pooled_speedup_pct", 100 * (pooled_fps(b) / pooled_fps(a) - 1) if a else None)
    speed = {zone: mean(values) for zone, values in ratios.items()}
    span = list(speed.values())
    def percent(rate):
        return _fmt(rate, "+.2f", "%")
    stats = [
        ("Cross-game speedup", percent(pooled), f"{len(a)} matched scenarios · pooled FPS vs {_e(Path(baseline).name)}"),
        ("Amusement Park", percent(speed.get("amusement_park")), f"FPS change vs {_e(Path(baseline).name)}"),
        ("Location median", percent(median(span) if span else None),
         f"Min {percent(min(span))} · Max {percent(max(span))}" if span else "No paired locations"),
        ("P99 delta", _fmt(_avg(p99), "+.2f", " ms"), "Mean frame time change · lower is better"),
        ("GPU pass savings", _fmt(_avg(savings), "+,.1f", " µs"), "Mean time saved per frame"),
        ("VVL errors", _fmt(errors, ",d"), "Vulkan validation"),
        ("Uncovered shaders", _fmt(uncovered, ",d"), "Unique shader hashes"),
    ]
    return "".join(f'<article><small>{label}</small><strong>{value}</strong><span>{note}</span></article>'
                   for label, value, note in stats)


_STYLE = """
:root{color-scheme:dark;--ink:#eef3fd;--sub:#a4b4cd;--teal:#61e3c2;--line:#283649}
*{box-sizing:border-box}body{margin:0;background:#0b111c;color:var(--ink);font:15px/1.5 system-ui,sans-serif;
font-variant-numeric:tabular-nums}main{max-width:1380px;margin:auto;padding:44px 4vw}
header{display:flex;align-items:end;justify-content:space-between;gap:12px;flex-wrap:wrap;margin-bottom:26px}
h1,h2{letter-spacing:-.035em;margin:0;font-weight:600}h1{font-size:clamp(28px,4vw,48px)}
h2{font-size:23px;margin:0 0 18px}h2 em{font:14px monospace;color:var(--teal);margin-right:16px}
small,figcaption,.legend,article span,header span,.empty{color:var(--sub);font-size:13px}
header small{color:var(--teal);font:600 12px monospace;letter-spacing:.16em}
.cards{display:grid;grid-template-columns:repeat(auto-fit,minmax(236px,1fr));gap:12px}
section,footer,article{background:#121c2b;border:1px solid var(--line);border-radius:12px;padding:22px;min-width:0}
article:first-child{background:#122c30;border-color:#286052}
article:first-child strong{color:var(--teal)}strong{display:block;font-size:30px;font-weight:600;letter-spacing:-.03em}
section,footer{margin-top:20px}a{color:var(--teal);text-decoration:none}a:hover{text-decoration:underline}
nav,.legend{display:flex;flex-wrap:wrap;gap:10px 24px;margin:20px 0;font-size:13px}
i{display:inline-block;width:10px;height:10px;border-radius:3px;margin-right:6px}
.scroll{overflow:auto}svg{display:block;min-width:880px;width:100%;font:14px system-ui;fill:var(--ink)}
svg g:hover text{fill:var(--teal)}svg g rect:hover{stroke:white}
table{width:100%;border-collapse:collapse;font-size:13px;white-space:nowrap}th{font-weight:500;color:var(--sub)}
td,th{padding:12px;border-bottom:1px solid var(--line);text-align:left}tbody tr:hover{background:#1b2b40}
code{font:12px monospace;display:inline-block;max-width:28ch;white-space:normal;overflow-wrap:anywhere}
details{border-top:1px solid var(--line);padding:14px 0}summary{cursor:pointer;font-weight:500}
b{display:inline-block;background:#22344b;padding:4px 10px;margin:4px;border-radius:5px;font:13px monospace}
figure{margin:18px 0 0;overflow:auto}figcaption{margin-bottom:6px}img{display:block;width:100%;cursor:zoom-in}
img:active{width:auto;max-width:none;cursor:zoom-out}pre{white-space:pre-wrap;overflow-wrap:anywhere;color:var(--sub)}
@media(max-width:600px){main{padding:22px 12px}section,article,footer{padding:14px}}
"""


def generate_html_report(run_dir: Path, out_html: Path | None = None) -> Path:
    root = Path(run_dir).resolve()
    if not root.is_dir():
        raise NotADirectoryError(root)
    out = Path(out_html) if out_html is not None else root / "report.html"
    groups = defaultdict(list)
    comparisons, shaders, audits, validation = [], [], [], []
    summary = {}
    discovery = False
    for path in sorted(root.rglob("*.json")):
        if path.is_symlink() or path.name.endswith((".meta.json", ".audit.json")):
            continue
        doc = json.loads(path.read_text(encoding="utf-8"))
        if isinstance(doc, list):
            doc = {"results": doc}
        if not isinstance(doc, dict):
            continue
        if path == root / "summary.json":
            summary = doc
        fallback = path.parent.name if path.stem in ("summary", "result") else path.stem
        for key, row in _records(doc, fallback):
            if row not in groups[key]:
                groups[key].append(row)
        if "mae_rgb" in doc:
            comparisons.append((path.parent, doc))
        visual = doc.get("visual") or []
        if isinstance(visual, dict):
            visual = [visual]
        for comp in visual:
            if isinstance(comp, dict):
                comparisons.append((path.parent, comp))
        coverage = doc.get("discover", doc)
        if isinstance(coverage, dict):
            for key in ("uncovered_hotspots", "uncovered_shaders", "hotspots"):
                if isinstance(coverage.get(key), list):
                    discovery = True
                    shaders.extend(row for row in coverage[key]
                                   if isinstance(row, dict) and not row.get("covered"))
                    break
        vvl = doc.get("vvl", doc)
        if isinstance(vvl, dict):
            count = vvl.get("vvl_errors", vvl.get("error_count"))
            if count is None and ("vvl" in doc or path.stem == "vvl"):
                count = vvl.get("errors")
            if count is not None:
                validation.append(len(count) if isinstance(count, list) else int(count))
        audit = {k: doc[k] for k in ("environment", "gpu_guard", "gpu_clocks", "integrity",
                                      "protected_paths", "audit") if k in doc}
        if audit:
            audit_table = _environment(audit)
            integrity = audit.get("integrity")
            if isinstance(integrity, list) and integrity:
                passed = sum(s.get("protected_paths") == "verified" for s in integrity if isinstance(s, dict))
                audit_table += f"<p>Protected paths verified in {passed} of {len(integrity)} sessions</p>"
            opened = "" if audit_table else " open"
            audits.append(audit_table + f'<details{opened}><summary>{_e(path.relative_to(root))}</summary>'
                          f'<pre>{_e(json.dumps(audit, indent=2, ensure_ascii=False))}</pre></details>')
    builds = tuple(dict.fromkeys(key[2] for key in groups))
    if set(builds) <= {"Stock", "NVR 3.1"}:
        builds = ("Stock", "NVR 3.1")
    elif len(builds) == 1:
        builds = ("Stock", builds[0])
    rows = {key: _aggregate(groups[key]) for key in sorted(groups, key=lambda k: (k[0], k[1], builds.index(k[2])))}
    errors = summary.get("vvl_errors", sum(validation) if validation else None)
    uncovered = summary.get("uncovered_shader_count",
                            len({s["sha256"] for s in shaders if "sha256" in s}) if discovery else None)
    sections = [
        ("fps", f"{_e(Path(builds[0]).name)} vs {_e(Path(builds[1]).name)} · FPS", _chart(rows, builds)),
        ("gpu", "GPU pass breakdown · µs per frame", _chart(rows, builds, gpu=True)),
        ("activation", "NVR activation rates", _matrix(rows)),
        ("shaders", "Uncovered Zone-Specific Shader Hotspots", _hotspots(shaders)),
        ("visual", "Visual Diff · 2× nearest neighbor", _gallery(root, comparisons)),
    ]
    links = "".join(f'<a href="#{key}">{label.split(" · ")[0]}</a>' for key, label, _ in sections)
    blocks = "".join(f'<section id="{key}"><h2><em>{i:02}</em>{title}</h2>{body}</section>'
                     for i, (key, title, body) in enumerate(sections, 1))
    page = f"""<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>NieR DevBench · {_e(root.name)}</title><style>{_STYLE}</style></head>
<body><main><header><div><small>NIER / DEVBENCH</small><h1>Renderer benchmark</h1></div>
<span>{_e(root.name)} · {len({key[0] for key in rows})} locations</span></header>
<div class="cards">{_cards(rows, summary, errors, uncovered, builds)}</div>
<nav>{links}<a href="#audit">Integrity audit</a></nav>{blocks}
<footer id="audit"><h2><em>06</em>Environment &amp; integrity audit</h2>
<p class="empty">GPU clocks · P0 residency · throttle checks · protected paths</p>
{"".join(audits) or EMPTY}</footer></main></body></html>"""
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(page, encoding="utf-8")
    return out
