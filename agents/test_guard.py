import os
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

import guard


class GuardTest(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.src = self.root / "work tree/nvr23"
        for name in ["tests/run.sh", "build.sh", "bridge/build-layer.sh", "tools/paired.py", "src/layer.cpp"]:
            path = self.src / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.touch()

    def test_denies_direct_calls(self):
        for command in [
            "./build.sh", "bash -eu ./tests/run.sh", "set -eu; bash -c './bridge/build-layer.sh'",
            f'SRC="{self.src}"; python3 -B "$SRC/tools/paired.py" input',
            f'cd "{self.src}" && ./build.sh', 'g++ -c src/layer.cpp',
            "X=1 ./build.sh && echo pass", "env FOO=bar /usr/bin/bash tests/run.sh",
            "ls | tee file\n./build.sh", "steam -applaunch 524220", "wine NieRAutomata.exe",
            'echo hi; (cd tests && ./run.sh)', 'cd .. && bash nvr23/tests/run.sh',
            '$HOME/.local/state/nier-devbench/builds/demo/run.sh', 'bash ~/.local/share/nier-vulkan-2.1/run.sh',
        ]:
            with self.subTest(command=command):
                self.assertTrue(guard.blocked(command, self.src))

    def test_allows_normal_development(self):
        for command in [
            "cat tests/run.sh", 'rg "tools/paired.py" README.md', "git diff -- ./build.sh",
            "echo 'bash ./build.sh'", "devbench test-nvr --src .", "devbench build-nvr --src . --dxvk",
            'DB="$HOME/Projects/nier-devbench/bin/devbench"; "$DB" test-nvr --src "$PWD"',
            "git status; cd ../..; ./build.sh", "python3 -m unittest", "blood test --release",
            "g++ -c /tmp/unrelated.cpp", "steam -applaunch 400", "ls tests",
        ]:
            with self.subTest(command=command):
                self.assertFalse(guard.blocked(command, self.src))
        self.assertFalse(guard.blocked("./tests/run.sh", self.root))
        self.assertFalse(guard.blocked("./build.sh", guard.DB.parents[1]))

    def test_requires_matching_verified_claims(self):
        receipt = "9" * 64
        self.assertTrue(guard.check_claim("NVR tests passed.", self.src))
        self.assertTrue(guard.check_claim("devbench analyze succeeded.", self.src))
        self.assertFalse(guard.check_claim("NVR tests failed.", self.src))
        self.assertFalse(guard.check_claim("I read the test-nvr implementation.", self.src))
        self.assertFalse(guard.check_claim("Tests passed.", self.root))
        with patch.object(guard, "EVIDENCE", self.root), patch.object(guard.subprocess, "run") as call:
            msg = f"test-nvr passed. DevBench evidence {receipt}"
            self.assertTrue(guard.check_claim(msg, self.src))
            (self.root / (receipt + ".json")).write_text('{"argv":["test-nvr"], "source":{"root":"example"}}')
            call.return_value.returncode = 0
            self.assertFalse(guard.check_claim(msg, self.src))
            self.assertTrue(guard.check_claim(msg.replace("test-nvr", "build-nvr"), self.src))
            self.assertIn("--src", call.call_args.args[0])
            call.return_value.returncode = 1
            self.assertTrue(guard.check_claim(msg, self.src))


if __name__ == "__main__":
    unittest.main()
