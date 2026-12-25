"""Offline runner tests. No Steam writes, X11, PipeWire, game or GPU required."""
import json
import hashlib
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import Mock, call, patch

from devbench import gpu_guard as gpu, locations, nvr_ops as ops, runner


class Scratch(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def use(self, module, **values):
        patched = patch.multiple(module, **values)
        patched.start()
        self.addCleanup(patched.stop)


class TestIntegrity(Scratch):
    def test_hash_size_and_mtime(self):
        path = self.root / "file"
        path.write_text("before")
        guard = runner.IntegrityGuard([path])
        before = guard.snapshot()
        self.assertEqual(before[str(path)]["size"], 6)
        self.assertEqual(before, guard.verify())
        path.write_text("BEFORE")
        t = before[str(path)]["mtime_ns"]
        os.utime(path, ns=(t, t))
        with self.assertRaisesRegex(RuntimeError, "CHANGED"):
            guard.verify()
        guard.snapshot()
        os.utime(path, ns=(t, t + 2000000))
        with self.assertRaises(RuntimeError):
            guard.verify()

    def test_directory_add_delete_and_symlink(self):
        guard = runner.IntegrityGuard([self.root])
        guard.snapshot()
        save = self.root / "save.dat"
        save.write_bytes(b"slot")
        with self.assertRaises(RuntimeError):
            guard.verify()
        guard.snapshot()
        save.unlink()
        with self.assertRaises(RuntimeError):
            guard.verify()
        save.symlink_to(self.root)
        with self.assertRaises(RuntimeError):
            guard.snapshot()

    def test_verify_on_exception(self):
        with self.assertRaisesRegex(RuntimeError, "CHANGED"):
            with runner.IntegrityGuard([self.root]):
                (self.root / "added").touch()
                raise ValueError()


GOOD = dict(pstate=0, core_mhz=1455, mem_mhz=3601, throttle_mask=0)
PMON = """# gpu pid type sm mem enc dec jpg ofa command
# Idx # C/G % % % % % % name
0 123 G 95 81 - - - - NieRAutomata.ex
0 231 G  4  2 - - - - gamescope
0 341 C+G -  1 - - - - t3code-v2 --gpu
0 425 G  0  - - - - - quickshell
1 508 G  2  4 - - - - render
"""
DESKTOP = [{"pid": 341, "command": "t3code-v2 --gpu", "sm": 0, "mem": 1}]


class TestGate(Scratch):
    def test_pmon_uses_columns_and_ignores_only_own_processes(self):
        self.assertEqual(gpu.PmonGuard.parse(PMON, [123, 231]), DESKTOP)
        self.assertEqual(gpu.PmonGuard.parse(PMON, index=1)[0]["pid"], 508)
        self.assertEqual(gpu.PmonGuard.parse("# gpu pid type sm mem command\n0 - - - - -"), [])
        with self.assertRaises(ValueError):
            gpu.PmonGuard.parse("Not Supported")

    def test_gate_thresholds_and_offenders(self):
        self.assertTrue(gpu.validate_sample(dict(GOOD, core_mhz=1400, mem_mhz=3500))["ok"])
        for field, value in (("pstate", 2), ("throttle_mask", 1), ("core_mhz", 1399), ("mem_mhz", 3499)):
            with self.subTest(field=field):
                self.assertEqual(gpu.validate_sample({**GOOD, field: value})["reasons"], [field])
        self.assertTrue(gpu.validate_sample(GOOD, DESKTOP)["retryable"])
        self.assertFalse(gpu.validate_sample(GOOD, [dict(command="ardia")])["retryable"])
        self.assertFalse(gpu.validate_sample(GOOD, compilers=["12 cc1plus"])["ok"])

    def gate(self):
        sampler, pmon = Mock(), Mock()
        sampler.read.return_value = GOOD
        pmon.sample.return_value = []
        return gpu.GpuGate(sampler=sampler, pmon=pmon, interval=60, retries=2,
                           lock=self.root / "bench", backoff=0)

    @patch.object(gpu, "active_compilers", return_value=[])
    def test_transient_pre_gate_and_full_window_retry(self, _):
        gate = self.gate()
        gate.pmon.sample.side_effect = [DESKTOP, [], DESKTOP, [], []]
        measure = Mock(side_effect=[1, 2])
        result = gate.run_window(measure)
        self.assertTrue(result["ok"])
        self.assertEqual(result["result"], 2)
        self.assertEqual(len(result["attempts"][0]["pre"]["history"]), 2)
        self.assertFalse(result["attempts"][0]["ok"])
        self.assertEqual(measure.call_count, 2)

    @patch.object(gpu, "active_compilers", return_value=["112 clang"])
    def test_compiler_blocks_callback(self, _):
        measure = Mock()
        self.assertFalse(self.gate().run_window(measure)["ok"])
        measure.assert_not_called()

    def test_cooperative_lock(self):
        path = self.root / "lock"
        with gpu.bench_lock(build=True, path=path):
            with self.assertRaises(BlockingIOError), gpu.bench_lock(path=path):
                self.fail("overlap")


class TestLocations(Scratch):
    def test_seed_schema(self):
        catalog = locations.load_locations()
        self.assertEqual(set(catalog), set("amusement_park city_ruins_center city_ruins_crater "
                                         "desert_center flooded_city forest_kingdom pascals_village "
                                         "resistance_camp abandoned_factory bunker".split()))
        self.assertTrue(all(spec.verified and spec.player_pos is not None for spec in catalog.values()))

    def test_verification_and_vectors(self):
        row = json.loads(locations.CATALOG.read_text())["locations"][0]
        for changes in (dict(verified=True, player_pos=None), dict(verified=1), dict(player_pos=[1, 2]),
                        dict(player_rot_y=float("inf")), dict(camera_up=[0, 0, 0]),
                        dict(transporter_id=False), dict(name=""), dict(extra=True)):
            with self.subTest(changes=changes), self.assertRaises(ValueError):
                locations.LocationSpec.from_dict(dict(row, **changes))
        spec = locations.LocationSpec.from_dict(dict(
            row, verified=True, phase_group=1, subphase="a", player_pos=[1, 2, 3], player_rot_y=0,
            camera_eye=[1, 1, 1], camera_target=[0, 0, 0], camera_up=[0, 1, 0], camera_fov=60))
        self.assertEqual(spec.player_pos, (1, 2, 3))

    def test_duplicates_and_schema_version(self):
        path = self.root / "locations.json"
        doc = json.loads(locations.CATALOG.read_text())
        doc["locations"].append(doc["locations"][0])
        path.write_text(json.dumps(doc))
        with self.assertRaisesRegex(ValueError, "Duplicate"):
            locations.load_locations(path)
        doc["schema_version"] = 2
        path.write_text(json.dumps(doc))
        with self.assertRaises(ValueError):
            locations.load_locations(path)


class TestAudio(unittest.TestCase):
    def test_guard_does_not_change_default(self):
        audio = runner.AudioSinkGuard("test")
        audio._pactl = Mock(side_effect=["hardware", "1 hardware", "7", "2 devbench-null_test",
                                         "hardware", "7 module-null-sink sink_name=devbench-null_test",
                                         "", "1 hardware", "hardware"])
        with audio:
            self.assertEqual(audio.module_id, 7)
        self.assertIn(call("unload-module", "7"), audio._pactl.call_args_list)
        self.assertNotIn("set-default-sink", str(audio._pactl.mock_calls))

    def test_reused_id_and_changed_default(self):
        audio = runner.AudioSinkGuard("test", module_id=7, default_sink="hardware")
        audio._pactl = Mock(side_effect=["7 module-null-sink sink_name=other", "1 other", "other"])
        with self.assertRaisesRegex(RuntimeError, "Default sink"):
            audio.stop()
        self.assertNotIn("unload-module", str(audio._pactl.mock_calls))

    def test_residual_sink(self):
        audio = runner.AudioSinkGuard("test", module_id=7, default_sink="hardware")
        audio._pactl = Mock(side_effect=["", "1 devbench-null_test"])
        with self.assertRaisesRegex(RuntimeError, "Failed to remove"):
            audio.stop()


class TestRunner(Scratch):
    def setUp(self):
        super().setUp()
        self.use(runner, STATE_ROOT=self.root, ACTIVE_SESSION=self.root / "sessions/active.json")
        self.use(ops, STATE_ROOT=self.root)
        self.session = dict(build="stock", display=":87", work_dir=str(self.root / "game"),
                            log_dir=str(self.root / "log"), prof_dir=str(self.root / "prof"),
                            ipc_port=17920, sink="devbench-null_test")

    @patch.dict(os.environ, {"DISPLAY": ":0", "WAYLAND_DISPLAY": "wayland-0",
                             "NIER_SCENE": "1", "VK_INSTANCE_LAYERS": "renderer",
                             "VK_LAYER_PATH": "other", "WINEDLLOVERRIDES": "dxgi=n"})
    def test_stock_is_clean(self):
        cmd, env = runner.game_command(self.session, profiler=False)
        self.assertEqual(cmd, [str(runner.RUNTIME / "run"), "--", str(runner.PROTON / "proton"),
                               "run", str(self.root / "game/NieRAutomata.exe")])
        self.assertFalse({"WAYLAND_DISPLAY", "NIER_SCENE", "VK_INSTANCE_LAYERS",
                          "VK_LAYER_PATH", "WINEDLLOVERRIDES"} & env.keys())
        self.assertEqual(env["STEAM_COMPAT_DATA_PATH"], str(self.root / "prefix"))
        self.assertEqual(env["PULSE_SINK"], self.session["sink"])
        self.assertEqual(env["DISPLAY"], ":87")
        self.assertEqual(env["SteamAppId"], "524220")

    def test_proxy_highfps_and_private_nvr(self):
        _, env = runner.game_command(self.session, proxy="xinput1_4.dll", highfps=True)
        self.assertEqual(env["WINEDLLOVERRIDES"], "xinput1_4=n,b;dinput8=n,b")
        self.assertIn(self.session["work_dir"], env["WINEPATH"])
        self.assertTrue(env["PATH"].startswith(self.session["work_dir"]))
        self.session.update(build="live-v31", capture=True)
        cmd, env = runner.game_command(self.session, proxy="xinput1_4.dll", syncval=True,
                                       highfps=True, options={"NIER_FSR": "off"})
        self.assertEqual(cmd[0], str(self.root / "nvr/run.sh"))
        self.assertNotIn(str(runner.LIVE), " ".join(cmd))
        self.assertIn("VK_LAYER_LOCAL_nier_devbench", env["VK_INSTANCE_LAYERS"])
        self.assertIn("VK_LAYER_KHRONOS_validation", env["VK_INSTANCE_LAYERS"])
        self.assertEqual(env["DEVBENCH_CAPTURE_ENABLE"], "1")
        self.assertEqual(env["NIER_FPS"], "unlimited")
        self.assertEqual(env["NIER_FSR_MENU"], "0")
        self.assertIn("SYNCHRONIZATION", env["VK_LAYER_ENABLES"])
        with self.assertRaises(ValueError):
            runner.game_command(self.session, proxy="dxgi.dll")
        with self.assertRaises(ValueError):
            runner.game_command(self.session, options={"DISPLAY": ":0"})

    @patch("shutil.which", return_value="/sysroot/gamescope")
    def test_ready_pipe_and_display_safety(self, _):
        cmd, env = runner.gamescope_command(7)
        self.assertEqual(cmd[-2:], ["-R", "7"])
        self.assertIn("headless", cmd)
        self.assertNotIn("DISPLAY", env)
        self.assertNotIn("WAYLAND_DISPLAY", env)
        self.assertEqual(runner.private_display(":2 gamescope-0\n", ":1"), ":2")
        for value in ("", ":0", ":1", "desktop:2", ":0.0", "wayland-0"):
            with self.assertRaises(RuntimeError):
                runner.private_display(value, ":1.0")

    def test_frame_tail_ignores_incomplete_record(self):
        (self.root / "frames-18.csv").write_text(
            "frame,mono_ns,swap_w,swap_h\n1,89,1600,900\n2,90,2560,14")
        self.assertEqual(runner._latest_frame(self.root), (89, 1600, 900))

    def test_prefix_save_overlay_and_redirect_guard(self):
        real, lab = self.root / "source", self.root / "lab"
        self.use(runner, SAVES=real, LAB=lab)
        (self.root / "prefix/pfx/drive_c").mkdir(parents=True)
        real.mkdir()
        (real / "SlotData_0.dat").write_text("real")
        (lab / "opts/high").mkdir(parents=True)
        for name in ("Graphic.ini", "SystemData.dat", "GameData.dat"):
            (lab / "opts/high" / name).write_text("preset")
        runner._prepare_prefix(True)
        dest = runner._prefix_saves()
        self.assertEqual((dest / "Graphic.ini").read_text(), "preset")
        (dest / "SlotData_0.dat").write_text("mutated")
        (dest / "extra").touch()
        runner._prepare_prefix(False)
        self.assertEqual((dest / "SlotData_0.dat").read_text(), "real")
        self.assertFalse((dest / "extra").exists())
        runner._discard_saves()
        dest.symlink_to(real)
        with self.assertRaises(RuntimeError):
            runner._discard_saves()
        self.assertEqual((real / "SlotData_0.dat").read_text(), "real")

    def test_stale_session_cleanup_never_follows_saved_work_dir(self):
        (self.root / "sessions").mkdir()
        keep = self.root / "keep"
        keep.mkdir()
        runner._save(dict(id="0" * 32, work_dir=str(keep)))
        with patch.object(runner, "_stop_scope") as stop:
            runner.SessionManager().stop()
            self.assertEqual(stop.call_count, 2)
        self.assertTrue(keep.exists())
        self.assertIsNone(runner.load_active_session())

    def test_scope_and_path_injection(self):
        with self.assertRaises(ValueError):
            runner._scope("../session", "game")
        with self.assertRaises(ValueError):
            runner.resolve_build("../live")
        self.assertIsNone(runner.resolve_build("stock"))
        self.assertEqual(runner.resolve_build("live-v31"), runner.LIVE)

    def test_complete_session_retry_and_stop(self):
        source = self.root / "source"
        source.mkdir()
        exe = source / "NieRAutomata.exe"
        exe.write_bytes(b"fixture")
        saves = source / "saves"
        saves.mkdir()
        (saves / "SlotData_0.dat").write_text("real")
        (self.root / "prefix/pfx/drive_c").mkdir(parents=True)
        self.use(runner, GAME=source, EXE=exe, SAVES=saves, PROTECTED=(exe, saves),
                 EXE_SHA256=hashlib.sha256(b"fixture").hexdigest())
        manager = runner.SessionManager()
        def fake_scope(session):
            session.update(display=":87", gamescope_pid=70)
        manager._gamescope = fake_scope
        manager._spawn = Mock(return_value=71)
        with (patch.object(runner, "bootstrap", side_effect=[TimeoutError(), None]),
              patch.object(runner.AudioSinkGuard, "start"),
              patch.object(runner.AudioSinkGuard, "stop") as audio_stop,
              patch.object(runner, "_stop_scope") as stop):
            session = manager.start("stock", profile=False, companion=False, high=False)
            self.assertEqual(manager._spawn.call_count, 2)
            self.assertEqual(runner.load_active_session()["pid"], 71)
            work = Path(session["work_dir"])
            self.assertFalse((work / exe.name).samefile(exe))
            self.assertTrue((work / "data").is_symlink())
            self.assertEqual([work.parent], list(work.parent.parent.glob("*/")))
            (runner._prefix_saves() / "SlotData_0.dat").write_text("mutated")
            runner.SessionManager().stop()
            self.assertFalse(work.exists())
            self.assertFalse(runner._prefix_saves().exists())
            self.assertEqual((saves / "SlotData_0.dat").read_text(), "real")
            self.assertEqual(audio_stop.call_count, 2)
            self.assertEqual(stop.call_count, 4)

    def test_startup_stall_and_frozen_profiler_send_no_input(self):
        with (patch.object(runner, "GameWindow") as window, patch.object(runner, "time") as clock,
              patch.object(runner, "_latest_frame") as latest):
            window.return_value.geometry.return_value = runner.TARGET
            for size, message in (((1600, 900), "1600x900"), (runner.TARGET, "Frozen")):
                clock.monotonic.side_effect = range(500)
                latest.side_effect = ((i if size != runner.TARGET else 1, *size) for i in range(1, 200))
                with self.assertRaisesRegex(TimeoutError, message):
                    runner.bootstrap(self.session, title_delay=50)
            window.return_value.tap.assert_not_called()

    def test_title_sequence_waits_for_stable_gameplay(self):
        with (patch.object(runner, "GameWindow") as window, patch.object(runner, "time") as clock,
              patch("devbench.ipc.CompanionClient") as client):
            clock.monotonic.side_effect = range(500)
            window.return_value.geometry.return_value = runner.TARGET
            window.return_value.pid = 60
            client.return_value.state.side_effect = [
                *[dict(is_loading=True)] * 8,
                dict(in_gameplay=True),
            ]
            runner.bootstrap(self.session, profiler=False, companion=True, title_delay=1)
            self.assertTrue(self.session["gameplay_verified"])
            self.assertEqual(self.session["pid"], 60)
            self.assertEqual(window.return_value.tap.call_args_list,
                             [call(key) for key, _ in runner.LOAD_SLOT])
            client.return_value.wait_ready.assert_called_once()

    def test_focus_mismatch_blocks_xtest(self):
        window = runner.GameWindow.__new__(runner.GameWindow)
        window.x, window.xt, window.d = Mock(), Mock(), object()
        window._focused = Mock(return_value=False)
        with self.assertRaisesRegex(RuntimeError, "lost focus"):
            window.tap("Return")
        window.xt.XTestFakeKeyEvent.assert_not_called()
        window.x.XUngrabServer.assert_called_once()


class TestNvr(Scratch):
    def test_route_fixture_copy(self):
        archive = self.root / "archive"
        self.use(ops, ARCHIVE=archive)
        for route in ops.ROUTES:
            path = archive / route
            path.mkdir(parents=True)
            for name in ("camera.csv", "frames.csv.gz", "summary.csv", "unrelated"):
                (path / name).touch()
        work = self.root / "work/nvr"
        ops._route_fixtures(self.root / "source/nvr", work)
        for route in ops.ROUTES:
            self.assertEqual({p.name for p in (work.parent / route).iterdir()},
                             {"camera.csv", "frames.csv.gz", "summary.csv"})

    def test_validate_name(self):
        for name in ("", ".", "..", ".stage", "/path", "a/b", "stock", "live-v31", "a\n"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                ops.validate_stage_name(name)
        self.assertEqual(ops.validate_stage_name("candidate-3.1"), "candidate-3.1")

    def test_source_and_state_symlinks(self):
        self.use(ops, STATE_ROOT=self.root)
        (self.root / "builds").symlink_to(self.root)
        with self.assertRaises(ValueError):
            ops.state_dir("builds")
        with self.assertRaises(ValueError):
            ops.validate_source(self.root)
        for name in ("build.sh", "bridge/build.sh", "bridge/build-layer.sh", "tests/run.sh", "run.sh"):
            path = self.root / name
            path.parent.mkdir(exist_ok=True)
            path.touch()
        self.assertEqual(ops.validate_source(self.root), self.root)
        (self.root / "build.sh").unlink()
        (self.root / "build.sh").symlink_to(self.root / "run.sh")
        with self.assertRaises(ValueError):
            ops.validate_source(self.root)

    def test_sysroot_and_host_paths(self):
        env = ops.tool_env()
        self.assertIn(str(ops.DEV / "bin"), env["PATH"].split(":"))
        self.assertIn(str(ops.DEV / "lib"), env["LD_LIBRARY_PATH"].split(":"))
        self.assertIn(os.environ["PATH"], env["PATH"])

    @patch("subprocess.check_output")
    def test_git_leak_scan(self, output):
        for name in ("my capture.rdc", "SlotData_0.dat", "Game.EXE", "Graphic.ini", "large.datx"):
            (self.root / name).write_bytes(b"012345")
            output.return_value = b"?? " + os.fsencode(name) + b"\0"
            with self.subTest(name=name), self.assertRaises(RuntimeError):
                ops.scan_leaks(self.root, limit=5 if name == "large.datx" else 10)
        output.return_value = b" D removed.exe\0"
        ops.scan_leaks(self.root)


if __name__ == "__main__":
    unittest.main()
