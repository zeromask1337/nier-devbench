"""Offline checks for the macOS transport. No launcher, SSH or game needed."""
from pathlib import Path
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
    @patch.object(fx, "output", return_value="40 1 40\n41 40 41\n42 40 40\n70 1 70")
    def test_teardown_only_owns_vm_and_helper_groups(self, ps, kill, _):
        machine = fx.Machine(self.root)
        machine.vm = Mock(pid=40)
        machine.vm.poll.return_value = None
        machine.close()
        self.assertEqual(machine.groups, {40, 41})
        self.assertEqual(ps.call_count, 3)
        self.assertEqual(machine.vm.wait.call_count, 2)
        for group in (40, 41):
            for sig in (signal.SIGTERM, signal.SIGKILL):
                kill.assert_any_call(group, sig)
        self.assertEqual(kill.call_count, 4)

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
    def test_snapshot_failure_still_reaps_known_groups(self, kill, _):
        machine = fx.Machine(self.root)
        machine.groups.add(40)
        machine.vm = Mock(pid=40)
        machine.capture_groups = Mock(side_effect=OSError())
        with self.assertRaises(RuntimeError):
            machine.close()
        kill.assert_any_call(40, signal.SIGTERM)
        kill.assert_any_call(40, signal.SIGKILL)
        machine.vm.wait.assert_called_with(timeout=3)

    @patch.object(fx.time, "sleep")
    @patch.object(fx, "alive", return_value=True)
    @patch.object(fx.os, "killpg")
    def test_orphan_blocks_success(self, *_):
        machine = fx.Machine(self.root)
        machine.groups.add(40)
        machine.vm = Mock(pid=40)
        machine.vm.poll.return_value = 0
        with self.assertRaises(RuntimeError):
            machine.close()


if __name__ == "__main__":
    unittest.main()
