"""Offline cross-build checks. No game, Wine prefix or Steam files needed."""

import os
from pathlib import Path
import re
import shutil
import subprocess
import unittest


ROOT = Path(__file__).resolve().parents[1]
DLL = ROOT / "companion/build/xinput1_4.dll"
DEV = Path(os.environ.get("DEV", "/home/flippy/.cache/na-render.r0A5gU24/dev"))
EXPORTS = {
    2: "XInputGetState",
    3: "XInputSetState",
    4: "XInputGetCapabilities",
    5: "XInputEnable",
    7: "XInputGetBatteryInformation",
    8: "XInputGetKeystroke",
    10: "XInputGetAudioDeviceIds",
}


class CompanionBuildTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = "x86_64-w64-mingw32-g++"
        if not (DEV / "usr/bin" / compiler).is_file() and not shutil.which(compiler):
            raise unittest.SkipTest("MinGW-w64 x64 compiler unavailable")
        if not shutil.which("llvm-readobj"):
            raise unittest.SkipTest("llvm-readobj unavailable")
        build = subprocess.run([ROOT / "companion/build.sh"], cwd=ROOT, text=True,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
        if build.returncode or re.search(r"\b(warning|error):", build.stdout, re.I):
            raise AssertionError(f"Companion build failed or emitted diagnostics\n{build.stdout}")

    @staticmethod
    def inspect(*options):
        return subprocess.check_output(["llvm-readobj", *options, DLL], text=True, cwd=ROOT)

    def test_x64_dll(self):
        headers = self.inspect("--file-headers", "--sections")
        self.assertIn("Machine: IMAGE_FILE_MACHINE_AMD64", headers)
        self.assertIn("IMAGE_FILE_DLL ", headers)
        self.assertIn("IMAGE_DLL_CHARACTERISTICS_NX_COMPAT", headers)
        sections = re.findall(r"Section \{(.*?)\n  \}", headers, re.S)
        self.assertTrue(sections)
        for section in sections:
            if "IMAGE_SCN_MEM_EXECUTE" in section:
                self.assertNotIn("IMAGE_SCN_MEM_WRITE", section)

    def test_xinput_ordinals(self):
        exports = self.inspect("--coff-exports")
        entries = re.findall(r"Ordinal: (\d+)\s+Name:[ \t]*(\w*)\s+RVA: (0x[\da-fA-F]+)", exports)
        self.assertEqual(len(entries), exports.count("Export {"))
        # LLVM also emits zero-RVA entries for holes 6 and 9.
        live = [(int(n), name, int(addr, 16)) for n, name, addr in entries if int(addr, 16)]
        self.assertEqual({ordinal: name for ordinal, name, _ in live}, EXPORTS)
        self.assertEqual(len({addr for _, _, addr in live}), len(EXPORTS))

    def test_standalone_imports(self):
        imports = self.inspect("--coff-imports")
        libraries = {lib.lower() for lib in re.findall(r"Name: (\S+)", imports)}
        self.assertTrue({"kernel32.dll", "ws2_32.dll"} <= libraries)
        for lib in libraries:
            self.assertFalse(lib.startswith(("xinput", "libstdc++", "libgcc", "libwinpthread")), lib)


if __name__ == "__main__":
    unittest.main()
