"""Offline checks for the macOS transport. No launcher, SSH or game needed."""
from contextlib import ExitStack, redirect_stdout
from io import StringIO
from pathlib import Path
import runpy
import plistlib
import signal
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import fx_host as fx


class HostTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.source = self.root / "source.img"
        self.layer = self.root / "layer.img"
        self.source.write_bytes(b"fixture")
        self.layer.write_bytes(b"layer")
        for variable, value in [("SOURCE", self.source), ("LAYER", self.layer)]:
            p = patch.object(fx, variable, value)
            p.start()
            self.addCleanup(p.stop)

    def test_guest_failure_labels_do_not_disclose_child_output(self):
        # The guest runs as one Python script sent over stdin. Simulate only
        # its bootstrap and the failed command, without a mount or SSH.
        script = Path(fx.__file__).with_name("fx_guest.py")
        with ExitStack() as stack:
            for name, result in [
                ("platform.machine", "aarch64"), ("pathlib.Path.home", Path("/home/steamos")),
                ("pathlib.Path.is_file", True), ("subprocess.check_output", b"virtiofs"),
                ("tempfile.mkdtemp", str(self.root)), ("os.chdir", None), ("os.umask", 0),
                ("shutil.copytree", None), ("sys.excepthook", None),
                ("pathlib.Path.read_text", '{"argv":["sweep"],"bundle":{}}'),
            ]:
                stack.enter_context(patch(name, return_value=result))
            stack.enter_context(patch.dict("os.environ", {}))
            run = stack.enter_context(patch("subprocess.run"))
            failures = [
                ("Unexpected CPU segment size", "Unexpected CPU segment size"),
                ("Invalid or oversized CPU segment 9", "Invalid or oversized CPU segment"),
                ("Enemy stop samples do not match", "Enemy stop samples"),
                ("Companion did not start the requested CPU recording. Check companion.log and the log directory.",
                 "CPU recording failed to start"),
                ("cpu_status: unsupported", "CPU status failed"),
                ("cpu_stop: failed", "CPU stop failed"),
                ("Guest busy during warmup", "Guest busy during warmup"),
                ("GPU gate rejected profile", "GPU gate rejected"),
                ("Timed out waiting for stable gameplay", "Timed out waiting for stable gameplay"),
                ("stabilize: arrival pending", "stabilize: arrival pending"),
                ("stabilize: arrival pending after phase mismatch at private",
                 "stabilize: arrival pending after phase mismatch"),
                ("stabilize: cannot pin player outside stable gameplay", "stabilize: cannot pin player"),
                ("stabilize: controlled player unavailable", "stabilize: controlled player unavailable"),
                ("stabilize: player in action 0xd3", "stabilize: player in action 0xd3"),
                ("unrecognized", "unclassified failure"),
            ]
            cases = [(f"devbench: {detail} /private/path", expected) for detail, expected in failures]
            label = "stabilize: arrival pending after phase mismatch"
            prefix = f"devbench: {label} at desert_center observed "
            cases.extend([
                ("devbench: Timed out waiting for camera FOV /private", "Timed out waiting for camera FOV"),
                ("devbench: Timed out waiting for destination phase observed 256 42", "phase mismatch group 256 hash 42"),
                ("devbench: Expected destination phase at desert_center observed 512 8", "phase mismatch group 512 hash 8"),
                ("devbench: Timed out waiting for destination phase observed 256 42 /private",
                 "Timed out waiting for destination phase"),
                (f"private\n{prefix}256 0\n", "phase mismatch group 256 hash 0"),
                (prefix + "1024 4294967295", "phase mismatch group 1024 hash 4294967295"),
                (prefix.replace("desert_center", "/private/path") + "256 123", label),
                ("private " + prefix + "256 123", label),
                (prefix + "256 123\n" + prefix + "512 456", label),
            ])
            for invalid in ["256 51_AB_MainDesert", "256 /private/path", "256 42 private", "256 42/path",
                            "256 -1", "256 007", "256 ٠", "256 4294967296", "256 10000000000", "999 123"]:
                cases.append((prefix + invalid, label))
            for stderr, expected in cases:
                with self.subTest(stderr=stderr):
                    run.return_value = Mock(returncode=1, stderr=stderr, stdout="private")
                    output = StringIO()
                    with self.assertRaises(SystemExit), redirect_stdout(output):
                        runpy.run_path(str(script), run_name="__main__")
                    self.assertEqual(output.getvalue(), f"guest benchmark: {expected}\n")
                    self.assertRegex(output.getvalue().strip(), r"^guest [A-Za-z0-9 :]{1,60}$")

    def test_teardown_failure_preserves_guest_label_and_hides_private_detail(self):
        machine = Mock(share=self.root)
        machine.benchmark.side_effect = RuntimeError("FX guest failed (status 1, guest benchmark: CPU row)")
        machine.close.side_effect = PermissionError("/private/path")
        with ExitStack() as stack:
            for name, result in [
                ("platform.machine", "arm64"), ("os.access", True), ("shutil.which", "fixture"),
                ("os.umask", 0), ("signal.signal", None),
            ]:
                stack.enter_context(patch(name, return_value=result))
            stack.enter_context(patch.object(fx.sys, "platform", "darwin"))
            for name, result in [("Machine", machine), ("private_clone", (self.root, 1, 2)),
                                 ("regular", True), ("stopped", None)]:
                stack.enter_context(patch.object(fx, name, return_value=result))
            temp = stack.enter_context(patch.object(fx.tempfile, "TemporaryDirectory"))
            temp.return_value.__enter__.return_value = str(self.root)
            with self.assertRaises(RuntimeError) as caught:
                fx.main(self.root / "result", {}, ["sweep"])
            self.assertEqual(str(caught.exception), "FX guest failed (status 1, guest benchmark: CPU row). "
                                                   "FX teardown failed (PermissionError)")
            machine.close.assert_called_once()

    def test_metrics_and_log(self):
        vm = "Mach Virtual Memory Statistics: (page size of 16384 bytes)\nPages free: 8.\nPages occupied by compressor: 4."
        data = fx.counters(vm, "total = 2048.00M  used = 3.25M", "System-wide memory free percentage: 80%")
        self.assertEqual(data, dict(free_bytes=131072, compressed_bytes=65536, swap_used_mib=3.25,
                                    swap_total_mib=2048, memory_free_pct=80))
        log = self.root / "vm.log"
        log.write_text("normal\n")
        self.assertFalse(any(fx.log_events(log).values()))
        log.write_text("timestamp query heap exhausted\nVK_ERROR_DEVICE_LOST\n")
        self.assertTrue(all(fx.log_events(log).values()))

    @patch.object(fx.sp, "run")
    def test_process_check(self, run):
        for status in (0, 2):
            run.return_value.returncode = status
            with self.assertRaises(RuntimeError):
                fx.stopped()
        run.return_value.returncode = 1
        fx.stopped()

    @patch.object(fx, "output", return_value="header\n/dev/test disk")
    @patch.object(fx.sp, "check_output")
    @patch.object(fx, "stopped")
    @patch.object(fx.sp, "run")
    def test_clone_insists_on_private_inode_and_apfs(self, run, stopped, info, _):
        info.return_value = plistlib.dumps({"FilesystemType": "hfs"})
        with self.assertRaises(RuntimeError):
            fx.private_clone(self.root)
        run.assert_not_called()
        info.return_value = plistlib.dumps({"FilesystemType": "apfs"})
        dest = self.root / "disposable.img"
        for fake in (lambda: dest.symlink_to(self.source), lambda: fx.os.link(self.source, dest),
                     lambda: dest.write_bytes(b"short")):
            run.side_effect = lambda *a, **k: fake()
            with self.assertRaises(RuntimeError):
                fx.private_clone(self.root)
            dest.unlink()
        run.side_effect = lambda *a, **k: dest.write_bytes(self.source.read_bytes())
        disk, before, clone = fx.private_clone(self.root)
        self.assertNotEqual(before[1], clone[1])
        self.assertEqual(disk, dest)
        run.assert_called_with(["/bin/cp", "-c", self.source, dest], check=True, timeout=10)
        stopped.assert_called()

    @patch.object(fx, "alive", return_value=False)
    @patch.object(fx.os, "killpg")
    @patch.object(fx, "output", return_value=f"{fx.os.getpid()} 1 20 1 now\n40 1 40 1 now\n"
                                           "41 40 41 1 now\n42 40 40 1 now\n70 1 70 1 now")
    def test_teardown_only_owns_vm_and_helper_groups(self, ps, kill, _):
        machine = fx.Machine(self.root)
        machine.vm = Mock(pid=40)
        machine.vm.poll.return_value = None
        machine.close()
        self.assertEqual(machine.groups, {40, 41})
        self.assertEqual(ps.call_count, 4)
        self.assertEqual(machine.vm.wait.call_count, 2)
        for group in (40, 41):
            for sig in (signal.SIGTERM, signal.SIGKILL):
                kill.assert_any_call(group, sig)
        self.assertEqual(kill.call_count, 4)

    @patch.object(fx, "output")
    @patch.object(fx.os, "killpg")
    def test_expired_and_reused_helper_groups_are_never_signalled(self, kill, ps):
        controller = f"{fx.os.getpid()} 1 20 1 now\n"
        machine = fx.Machine(self.root)
        machine.vm = Mock(pid=40)
        machine.vm.poll.return_value = None
        ps.return_value = controller + "40 1 40 1 old\n41 40 41 1 old\n42 40 42 1 old\n43 40 40 1 old"
        machine.capture_groups()
        self.assertEqual(machine.groups, {40, 41, 42})
        machine.vm.poll.return_value = 0
        # Group 41 is gone, 42 has been reused, 40 still has a helper.
        ps.return_value = controller + "42 1 42 1 new\n43 1 40 1 old"
        machine.capture_groups()
        self.assertEqual(machine.groups, {40})
        ps.return_value = controller + "40 1 40 0 new\n41 1 41 1 new\n42 1 42 1 new"
        machine.close()
        kill.assert_not_called()
        self.assertFalse(machine.groups)

    @patch.object(fx.time, "sleep")
    @patch.object(fx.os, "killpg", side_effect=PermissionError)
    @patch.object(fx, "output")
    def test_denied_signal_requires_a_confirmed_exit(self, ps, *_):
        controller = f"{fx.os.getpid()} 1 20 1 now"
        present = controller + "\n40 1 40 1 old"
        machine = fx.Machine(self.root)
        machine.vm = Mock(pid=40)
        machine.vm.poll.return_value = None
        ps.return_value = present
        self.assertTrue(fx.alive(40))
        with self.assertRaisesRegex(RuntimeError, "still present"):
            machine.close()
        ps.side_effect = [present, present, present, present, controller]
        machine.close()
        self.assertFalse(machine.groups)

    @patch.object(fx, "output", return_value="")
    def test_incomplete_process_list_cannot_clear_known_groups(self, _):
        machine = fx.Machine(self.root)
        machine.vm = Mock(pid=40)
        machine.groups.add(40)
        with self.assertRaises(ValueError):
            machine.capture_groups()
        self.assertEqual(machine.groups, {40})

    @patch.object(fx, "alive", return_value=False)
    @patch.object(fx.os, "killpg")
    def test_only_a_live_master_allows_graceful_wait(self, *_):
        machine = fx.Machine(self.root)
        machine.vm = Mock(pid=40)
        machine.vm.poll.return_value = 0
        machine.control = Mock()
        machine.control.is_socket.return_value = True
        machine.control_command = Mock()
        machine.close()
        self.assertEqual(machine.vm.wait.call_count, 3)
        machine.control_command.assert_any_call(fx.USER, "systemctl poweroff --no-block")
        machine.control_command.assert_any_call("-O", "exit", fx.USER)

    @patch.object(fx, "alive", return_value=False)
    @patch.object(fx.os, "killpg")
    def test_snapshot_failure_only_signals_owned_child(self, kill, _):
        machine = fx.Machine(self.root)
        machine.groups.add(40)
        machine.vm = Mock(pid=40)
        machine.vm.poll.return_value = None
        machine.capture_groups = Mock(side_effect=OSError())
        with self.assertRaises(RuntimeError):
            machine.close()
        kill.assert_not_called()
        machine.vm.send_signal.assert_any_call(signal.SIGTERM)
        machine.vm.send_signal.assert_any_call(signal.SIGKILL)
        machine.vm.wait.assert_called_with(timeout=3)

    @patch.object(fx, "output")
    @patch.object(fx.os, "killpg")
    def test_failed_refresh_then_reused_group_never_gets_a_signal(self, kill, ps):
        controller = f"{fx.os.getpid()} 1 20 1 now\n"
        machine = fx.Machine(self.root)
        machine.vm = Mock(pid=40)
        machine.vm.poll.return_value = None
        ps.return_value = controller + "40 1 40 1 old\n41 40 41 1 old"
        machine.capture_groups()
        machine.vm.poll.return_value = 0
        # A different group now has a leader at 41. Another has reused
        # group 40 and already lost its leader.
        replaced = controller + "41 1 41 1 new\n43 1 40 1 new"
        ps.side_effect = [OSError(), "", replaced, replaced]
        with self.assertRaisesRegex(RuntimeError, "teardown incomplete"):
            machine.close()
        kill.assert_not_called()
        self.assertFalse(machine.groups)

    @patch.object(fx.time, "sleep")
    @patch.object(fx, "alive", return_value=True)
    @patch.object(fx.os, "killpg")
    def test_orphan_blocks_success(self, *_):
        machine = fx.Machine(self.root)
        machine.groups.add(40)
        machine.vm = Mock(pid=40)
        machine.vm.poll.return_value = 0
        machine.capture_groups = Mock()
        with self.assertRaises(RuntimeError):
            machine.close()


if __name__ == "__main__":
    unittest.main()
