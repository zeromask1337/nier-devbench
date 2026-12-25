"""Offline component tests. No game, GPU, session or privileged paths required."""

import contextlib
import io
import json
import math
import os
from pathlib import Path
import re
import socketserver
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import MagicMock, Mock, patch
from xml.etree import ElementTree

from PIL import Image, ImageChops

from devbench import cli
from devbench.ipc import CompanionClient, ProfilerControl, tail_frames
from devbench.report import generate_html_report
from devbench.visual import BAR_HEIGHT, FRAME_SIZE, compare_images, ppm_to_png


class Workspace(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def save(self, img, name):
        path = self.root / name
        img.save(path)
        return path


class VisualTest(Workspace):
    def test_identical(self):
        a = self.save(Image.new("RGB", FRAME_SIZE, "navy"), "a.png")
        result = compare_images(a, a, self.root, num_crops=0)
        self.assertTrue(result["resolution_ok"])
        for key in ("mae_rgb", "rmse_rgb", "max_delta", "pct_diff_gt_2", "pct_diff_gt_8"):
            self.assertEqual(result[key], 0)
        self.assertIsNone(result["psnr_db"])
        self.assertEqual(json.loads((self.root / "comparison.json").read_text()), result)

    def test_known_delta_and_nearest_neighbor(self):
        a = Image.new("RGB", FRAME_SIZE, (10, 40, 100))
        a.putpixel((1280, 720), (30, 60, 120))
        b = ImageChops.add(a, Image.new("RGB", FRAME_SIZE, (2, 8, 11)))
        paths = self.save(a, "a.png"), self.save(b, "b.png")
        start = time.monotonic()
        result = compare_images(*paths, self.root)
        self.assertLess(time.monotonic() - start, 5, "check for Python full-frame pixel loops")
        self.assertEqual(result["mae_rgb"], 7)
        self.assertEqual(result["max_delta"], 11)
        self.assertEqual(result["pct_diff_gt_2"], 100)
        self.assertEqual(result["pct_diff_gt_8"], 100)
        self.assertAlmostEqual(result["rmse_rgb"], math.sqrt(63))
        self.assertAlmostEqual(result["psnr_db"], 10 * math.log10(255 ** 2 / 63))
        self.assertEqual(len(result["crops"]), 4)
        self.assertTrue((self.root / result["comparison_strip"]).is_file())
        center_found = False
        for crop in result["crops"]:
            x, y = crop["x"], crop["y"]
            with Image.open(self.root / crop["path"]) as strip:
                self.assertEqual(strip.size, (1920, BAR_HEIGHT + 640))
                for i, original in enumerate((a, b)):
                    actual = strip.crop((640*i, BAR_HEIGHT, 640*i + 640, strip.height))
                    roi = original.crop((x, y, x + 320, y + 320))
                    expected = roi.resize((640, 640), Image.Resampling.NEAREST)
                    self.assertIsNone(ImageChops.difference(actual, expected).getbbox())
                center_found |= x <= 1280 < x + 320 and y <= 720 < y + 320
        self.assertTrue(center_found)

    def test_thresholds_roi_and_size(self):
        a = self.save(Image.new("RGB", (800, 480)), "a.png")
        im = Image.new("RGB", (800, 480), (0, 0, 2))
        im.paste((8, 0, 0), (0, 0, 400, 480))
        im.paste((0, 80, 0), (700, 380, 800, 480))
        b = self.save(im, "b.png")
        result = compare_images(a, b, self.root, num_crops=1)
        self.assertFalse(result["resolution_ok"])
        self.assertEqual(result["crops"][0]["x"], 480)
        self.assertAlmostEqual(result["pct_diff_gt_2"], 50 + 100 / 38.4)
        self.assertAlmostEqual(result["pct_diff_gt_8"], 100 / 38.4)
        with self.assertRaises(ValueError):
            compare_images(a, self.save(im.resize((1, 1)), "c.png"), self.root)

    def test_ppm_lossless(self):
        image = Image.new("RGB", (16, 8), (201, 26, 77))
        src = self.save(image, "frame.ppm")
        with Image.open(ppm_to_png(src, self.root / "frame.png")) as png:
            self.assertEqual(png.format, "PNG")
            self.assertEqual(image.tobytes(), png.tobytes())


class ReportTest(Workspace):
    def test_analysis_to_report(self):
        from devbench.discover import analyze_coverage
        from devbench.profiler import analyze_profile

        profile = analyze_profile({
            "meta": {"frames": 1, "missing": 0}, "audit": {"sample_shading_draws": 0},
            "events": [{"frame": 1, "event": 1, "op": "dispatch", "gpu_us": 120,
                        "x": 80, "y": 80, "z": 1}],
            "shaders": [{"event": 1, "cs_sha": "d" * 64, "pipeline": 1, "dispatches": 1}],
        })
        catalog = MagicMock(fingerprints={})
        catalog.match.return_value = None
        discovery = analyze_coverage({"desert": profile}, catalog)
        summary = {"discover": discovery, "results": [
            {"location": "desert", "build": "stock", "profile": profile}]}
        (self.root / "summary.json").write_text(json.dumps(summary))
        page = generate_html_report(self.root).read_text()
        self.assertIn("C2 · 120.00 µs", page)
        self.assertIn("Uncovered · zone-specific", page)
        self.assertIn("d" * 64, page)

    def test_report(self):
        data = {"locations": [
            {"location": "amusement_park", "motion": "still",
             "stock": {"fps": 40, "p99_ms": 32, "passes_us": {"C2": 140}},
             "nvr": {"fps": 60, "p99_ms": 21, "passes_us": {"C2": 90, "R07": 10},
                     "activation_rates": {"seedOnce": .97}}},
            {"location": "desert_center", "motion": "orbit360", "stock_fps": 60, "nvr_fps": 65},
        ], "vvl": {"errors": 0}, "integrity": {"protected_paths": "verified"},
            "environment": {"GPU": "P0 <script>", "clocks": 2985}}
        (self.root / "summary.json").write_text(json.dumps(data))
        hotspots = [{"sha256": key * 64, "gpu_us": us, "zones": ["desert_center"],
                     "pass_tag": "R09", "draws": 15} for key, us in (("a", 12), ("b", 50))]
        (self.root / "discover.json").write_text(json.dumps({"uncovered_hotspots": hotspots}))
        path = self.save(Image.new("RGB", (96, 64)), "a.png")
        compare_images(path, path, self.root / "visual", crop_size=32, num_crops=1)
        page = generate_html_report(self.root, self.root / "out" / "report.html").read_text()
        self.assertTrue(page.startswith("<!doctype html>"))
        for token in ("+25.00%", "+50.00%", "-11.00 ms", "+40.0 µs", "97.0%", "orbit360",
                      "data:image/png;base64,", "PSNR ∞", "verified", "&lt;script&gt;", "<table"):
            self.assertIn(token, page)
        self.assertLess(page.index("b"*64), page.index("a"*64))
        self.assertNotIn("<script>", page)
        self.assertNotIn("https://", page)
        self.assertEqual(page.count("<img "), 2)
        charts = re.findall("<svg .*?</svg>", page, re.S)
        self.assertEqual(len(charts), 2)
        for chart in charts:
            self.assertTrue(ElementTree.fromstring(chart).findall(".//rect"))

    def test_per_location_and_missing_metrics(self):
        (self.root / "city.json").write_text(json.dumps({"build": "stock", "fps": 25}))
        page = generate_html_report(self.root).read_text()
        self.assertIn("city /", " ".join(page.split()))
        self.assertIn("25.00 FPS", page)
        self.assertIn("VVL errors</small><strong>—", page)


class CompanionTest(Workspace):
    def test_long_log(self):
        (self.root / "frames-1.csv").write_text("frame,mono_ns,dt_ms\n" + "".join(
            f"{i},{i * 3},1.25\n" for i in range(50000)))
        for i in (0, 100, 16000, 39141, 49998):
            window = ProfilerControl.tail_frames(self.root, 3 * i, 3 * i + 3)
            self.assertEqual([row["frame"] for row in window], [i, i + 1])

    def test_session_file_port(self):
        file = self.root / "active.json"
        file.write_text('{"ipc_port":18000}')
        with patch("devbench.ipc.ACTIVE_SESSION", file), patch.dict(os.environ, {}, clear=True):
            self.assertEqual(CompanionClient().port, 18000)
            file.unlink()
            self.assertEqual(CompanionClient().port, 17920)

    def test_round_trip(self):
        received = []
        states = iter([{"is_loading": True}, {"is_fading": True}, {"in_gameplay": True}])

        class Handler(socketserver.StreamRequestHandler):
            def handle(self):
                req = json.loads(self.rfile.readline())
                received.append(req)
                result = {"ok": True}
                if req["cmd"] == "state":
                    result.update(next(states, {"in_gameplay": True, "fps": 120, "phase_group": 200}))
                if req["cmd"] == "camera_unlock":
                    result = {"ok": False, "error": "locked"}
                self.wfile.write(json.dumps(result).encode() + b"\n")

        with socketserver.TCPServer(("127.0.0.1", 0), Handler) as server:
            thread = threading.Thread(target=server.serve_forever, args=(.01,), daemon=True)
            thread.start()
            try:
                port = server.server_address[1]
                with patch.dict(os.environ, {"DEVBENCH_IPC_PORT": str(port)}):
                    client = CompanionClient()
                self.assertTrue(client.ping()["ok"])
                self.assertTrue(client.wait_ready(settle_frames=1)["in_gameplay"])
                self.assertEqual(len(received), 4)
                client.camera_set((1, 2, 3), (0, 0, 0))
                self.assertEqual(received[-1]["up"], [0, 1, 0])
                client.camera_motion("pan_lr", speed=.5)
                self.assertEqual(received[-1]["speed"], .5)
                client.teleport(1, 2, 3)
                self.assertNotIn("rot_y", received[-1])
                self.assertEqual(client.warp(200, "start")["phase_group"], 200)
                with self.assertRaisesRegex(RuntimeError, "locked"):
                    client.camera_unlock()
                with self.assertRaises(TimeoutError):
                    client.wait_ready(timeout_s=.01, settle_frames=30)
            finally:
                server.shutdown()
                thread.join()

    def test_file_protocol(self):
        layer = ProfilerControl(self.root)
        with self.assertRaises(ValueError):
            layer.trigger_profile("../bad")
        with self.assertRaises(TimeoutError):
            layer.trigger_profile("silent", timeout_s=.01)
        self.assertFalse((self.root / "request").exists())
        commands = []
        def profiler():
            for kind in ("request", "capture"):
                path = self.root / kind
                end = time.monotonic() + 3
                while not path.exists() and time.monotonic() < end:
                    time.sleep(.005)
                command = path.read_text().strip()
                commands.append(command)
                path.unlink()
                if kind == "request":
                    (self.root / "test.done").touch()
                else:
                    Image.new("RGB", FRAME_SIZE).save(command)
                    Path(command + ".done").touch()
        worker = threading.Thread(target=profiler, daemon=True)
        worker.start()
        self.assertEqual(layer.trigger_profile("test", timeout_s=3), self.root / "test.done")
        with Image.open(layer.capture_png(self.root / "output.png", timeout_s=3)) as img:
            self.assertEqual(img.size, FRAME_SIZE)
        worker.join()
        self.assertEqual(commands[0], "profile test 24")
        self.assertFalse(Path(commands[1]).exists())
        (self.root / "frames-123.csv").write_text("frame,mono_ns,dt_ms\n1,123,4\n2,124,3.2\n3,125,1")
        self.assertEqual(tail_frames(self.root, 124, 125), [{"mono_ns": 124, "dt_ms": 3.2, "frame": 2}])


class CliTest(Workspace):
    def test_abba_and_cleanup(self):
        from devbench import gpu_guard, locations, runner

        zone = Mock(id="desert", player_pos=(1, 2, 3), verified=True)
        args = cli.build_parser().parse_args(["abba", "--a", "stock", "--b", "live-v31",
                                              "--locations", "all", "--pairs", "1",
                                              "--out", str(self.root)])
        with (patch.object(locations, "load_locations", return_value={"desert": zone}),
              patch.object(runner, "SessionManager") as manager_cls,
              patch.object(gpu_guard, "GpuGate") as gate_cls,
              patch.object(cli, "CompanionClient"),
              patch.object(cli, "_measure", return_value={"fps": 40, "first_frame": 5, "last_frame": 1205}) as measure):
            manager = manager_cls.return_value
            (self.root / "game.log").write_text("frame=600 seedOnceSkipped=10\nframe=1200 seedOnceSkipped=80\n")
            manager.start.return_value = dict(id="mock", ipc_port=1234, prof_dir=self.root,
                                              gamescope_pid=42, pid=1, log_dir=self.root)
            gate = gate_cls.return_value.__enter__.return_value
            gate.run_window.side_effect = lambda fn: dict(ok=True, result=fn(), attempts=[])
            summary = json.loads(cli.dispatch(args).read_text())
            self.assertEqual([row["build"] for row in summary["results"]],
                             ["stock", "live-v31", "live-v31", "stock"])
            self.assertEqual(manager.stop.call_count, 4)
            self.assertEqual(summary["results"][1]["activation_rates"], {"seedOnce": 1})
            measure.side_effect = RuntimeError("interrupted")
            with self.assertRaisesRegex(RuntimeError, "interrupted"):
                cli.dispatch(args)
            self.assertEqual(manager.stop.call_count, 5)

    def test_measurement(self):
        rows = [dict(result=0, swap_w=2560, swap_h=1440, dt_ms=ms, mono_ns=t, frame=t)
                for ms, t in zip((1000, 20, 30, 100), (1, 20000001, 50000001, 150000001))]
        with (patch.object(cli, "tail_frames", return_value=rows),
              patch.object(cli.time, "monotonic_ns", side_effect=[0, 60000000, 160000000]),
              patch.object(cli.time, "sleep")):
            stats = cli._measure(Mock(), Mock(), "still", .06)
        self.assertAlmostEqual(stats["fps"], 40)
        self.assertEqual(stats["p99_ms"], 30)

    def test_help(self):
        root = Path(__file__).resolve().parents[1]
        for cmd in ([root / "bin/devbench"], [sys.executable, "-m", "devbench"]):
            result = subprocess.run([*cmd, "--help"], cwd=root, capture_output=True, text=True, check=True)
            self.assertIn("build-nvr", result.stdout)
            self.assertIn("abba", result.stdout)

    def test_parse(self):
        parser = cli.build_parser()
        for line in ("session start --build stock --vvl --capture --profile", "session stop",
                     "camera motion run_forward --seconds 12", "camera lock", "state",
                     "sweep --build live-v31 --locations all --motion still,orbit360 --seconds 10",
                     "abba --a stock --b live-v31 --locations all --pairs 2", "discover --locations all",
                     "vvl --locations desert_center", "build-nvr --dxvk", "test-nvr --src .",
                     "report runs", "diff a.png b.png --out output"):
            with self.subTest(line=line):
                self.assertEqual(parser.parse_args(line.split()).command, line.split()[0])
        with patch.object(cli, "dispatch", return_value=None) as dispatch:
            self.assertEqual(cli.main(["warp", "desert_center", "--pos", "-1,2,-3"]), 0)
            self.assertEqual(dispatch.call_args.args[0].pos, (-1, 2, -3))
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            parser.parse_args("sweep --build stock --locations all --motion unknown".split())


if __name__ == "__main__":
    unittest.main()
