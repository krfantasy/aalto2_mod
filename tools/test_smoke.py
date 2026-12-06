"""Smoke test: a bundle opens in a process, and the patched one runs the mod's constructor.

build/loader_smoke opens a bundle's Mach-O with dlopen and resolves GetPluginFactory. The
pristine bundle must open and leave no trace. The patched bundle must also run the load
constructor of libaalto2mod.dylib, which writes a line to the file named by AALTO2MOD_LOG.
"""

import os
import subprocess
import tempfile
import unittest
from pathlib import Path

from tools import bundles

# Where cmake puts it, relative to the repository root the tests run from.
LOADER_SMOKE = "build/loader_smoke"


class SmokeTests(unittest.TestCase):
    def setUp(self) -> None:
        self._scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self._scratch.cleanup)

    def tmp(self, name: str) -> Path:
        """`name` inside this test's own temporary directory: a path that does not exist yet."""
        return Path(self._scratch.name) / name

    def smoke(self, executable: Path, env: dict[str, str]) -> None:
        """Runs loader_smoke on `executable`. Fails the test with the program's stderr when it
        does not exit 0."""
        try:
            subprocess.run([LOADER_SMOKE, str(executable)], env=env, check=True,
                           capture_output=True, timeout=60)
        except subprocess.CalledProcessError as error:
            stderr = error.stderr.decode(errors="replace").strip()
            self.fail(f"{LOADER_SMOKE} exited {error.returncode} on {executable}:\n{stderr}")

    def test_modded_bundle_loads_and_runs_the_dylib_constructor(self):
        log = self.tmp("log")
        env = {**os.environ, "AALTO2MOD_LOG": str(log)}
        self.smoke(bundles.modded_executable(), env)
        self.assertIn("aalto2mod loaded", log.read_text())

    def test_pristine_bundle_loads_without_the_mod(self):
        log = self.tmp("log")
        env = {**os.environ, "AALTO2MOD_LOG": str(log)}
        self.smoke(bundles.pristine_executable(), env)
        self.assertFalse(log.exists(), "the pristine bundle ran the mod's constructor")


if __name__ == "__main__":
    unittest.main()
