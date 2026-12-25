"""Pixel-exact comparisons. All full-frame arithmetic runs in Pillow."""

import json
import math
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFont, ImageOps, ImageStat

FRAME_SIZE = (2560, 1440)
BAR_HEIGHT = 36


def ppm_to_png(ppm_path: Path, png_path: Path) -> Path:
    png_path = Path(png_path)
    with Image.open(ppm_path, formats=["PPM"]) as frame:
        png_path.parent.mkdir(parents=True, exist_ok=True)
        frame.convert("RGB").save(png_path, "PNG", compress_level=3)
    return png_path


def _regions(delta: Image.Image, side: int, count: int) -> list[tuple[int, int]]:
    """Rank overlapping blocks by mean peak-channel delta, then sample scenic anchors."""
    if not count:
        return []
    w, h = delta.size
    stride = max(16, side // 2)
    blocks = delta.reduce(stride)
    scores = []
    for y in range(blocks.height):
        for x in range(blocks.width):
            score = sum(blocks.getpixel((i, j)) for i in range(x, min(x + 2, blocks.width))
                        for j in range(y, min(y + 2, blocks.height)))
            scores.append((score, x * stride, y * stride))
    scores.sort(key=lambda t: -t[0])
    anchors = [(w * x - side / 2, h * y - side / 2)
               for x, y in ((.5, .5), (.22, .23), (.5, .77), (.8, .36))]
    ranked = [(x, y) for _, x, y in scores]
    if scores[0][0]:
        anchors.insert(0, ranked[0])
    elif box := delta.getbbox():
        # Very sparse changes can vanish in an 8-bit block average.
        anchors.insert(0, (box[0] - side / 2, box[1] - side / 2))
    chosen = []
    for gap in (side * .7, 1, 0):
        for x, y in anchors + ranked:
            left = min(w - side, max(0, int(x)))
            top = min(h - side, max(0, int(y)))
            if all(max(abs(left - a), abs(top - b)) >= gap for a, b in chosen):
                chosen.append((left, top))
                if len(chosen) == count:
                    return chosen
    return chosen


def _strip(panels: tuple, labels: tuple[str, str, str], size: tuple[int, int],
           resample: Image.Resampling, path: Path) -> None:
    w, h = size
    strip = Image.new("RGB", (w * 3, h + BAR_HEIGHT), "#141d29")
    font = ImageFont.load_default(size=17)
    for index, (panel, label, color) in enumerate(zip(panels, labels, ("#afcaff", "#61e3c2", "#ffba76"))):
        header = Image.new("RGB", (w, BAR_HEIGHT), "#141d29")
        draw = ImageDraw.Draw(header)
        draw.rectangle((0, 0, 3, BAR_HEIGHT), color)
        draw.text((13, BAR_HEIGHT // 2), label, font=font, anchor="lm", fill=color)
        strip.paste(header, (index * w, 0))
        strip.paste(panel.resize(size, resample), (index * w, BAR_HEIGHT))
    strip.save(path, "PNG", compress_level=2)


def compare_images(img_a_path: Path, img_b_path: Path, out_dir: Path,
                   label_a: str = "Stock", label_b: str = "NVR 3.1",
                   crop_size: int = 320, num_crops: int = 4) -> dict:
    """Save a portable comparison.json and its PNGs. Null PSNR denotes infinity."""
    if crop_size < 1 or num_crops < 0:
        raise ValueError("crop_size must be positive and num_crops nonnegative")
    with Image.open(img_a_path) as first, Image.open(img_b_path) as second:
        if first.size != second.size:
            raise ValueError(f"Image dimensions differ: {first.size} vs {second.size}")
        a, b = first.convert("RGB"), second.convert("RGB")
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    w, h = a.size
    diff = ImageChops.difference(a, b)
    stat = ImageStat.Stat(diff)
    rmse = math.sqrt(sum(stat.sum2) / (3 * w * h))
    r, g, blue = diff.split()
    peak = ImageChops.lighter(ImageChops.lighter(r, g), blue)
    hist = peak.histogram()
    result = {
        "width": w, "height": h, "resolution_ok": a.size == FRAME_SIZE,
        "label_a": label_a, "label_b": label_b,
        "mae_rgb": sum(stat.sum) / (3 * w * h), "rmse_rgb": rmse,
        "psnr_db": 20 * math.log10(255 / rmse) if rmse else None,
        "max_delta": peak.getextrema()[1],
        "pct_diff_gt_2": 100 * sum(hist[3:]) / (w * h),
        "pct_diff_gt_8": 100 * sum(hist[9:]) / (w * h),
        "comparison_strip": "comparison_strip.png", "crops": [],
    }
    # Amplify the largest absolute channel difference, saturating at 255.
    heat = ImageOps.colorize(peak.point(lambda p: min(255, p * 8)),
                             "#000000", "#fff4a8", mid="#ed4939")
    labels = (label_a, label_b, "8× |delta|  /  max channel")
    panels = (a, b, heat)
    _strip(panels, labels, (640, max(1, round(640 * h / w))), Image.Resampling.LANCZOS,
           out / result["comparison_strip"])
    side = min(crop_size, w, h)
    for i, (x, y) in enumerate(_regions(peak, side, num_crops), start=1):
        box = (x, y, x + side, y + side)
        name = f"crop_{i:02}.png"
        _strip(tuple(im.crop(box) for im in panels), labels, (2 * side, 2 * side),
               Image.Resampling.NEAREST, out / name)
        result["crops"].append({"path": name, "x": x, "y": y, "size": side})
    (out / "comparison.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return result
