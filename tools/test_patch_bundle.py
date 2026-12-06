"""Tests for the bundle patcher: the patched arm64 slice, and the bundles it produces."""

import shutil
import struct
import subprocess
import tempfile
import unittest
from pathlib import Path

from tools import bundles, patch_bundle

LC_SEGMENT_64 = 0x19
LC_CODE_SIGNATURE = 0x1D


def fields_resigning_rewrites(thin: bytes) -> tuple[int, list[tuple[int, int]]]:
    """The signature's `dataoff` and the header fields codesign rewrites when it re-signs `thin`.

    The ad hoc signature is smaller than the vendor's, so codesign updates the `dataoff` and
    `datasize` of `LC_CODE_SIGNATURE`, and the `vmsize` and `filesize` of `__LINKEDIT`, the
    segment the signature ends. All of it is read from the slice's own load commands.
    """
    rewritten = []
    dataoff = 0
    for offset, cmd in bundles.load_commands(thin):
        if cmd == LC_CODE_SIGNATURE:
            dataoff = struct.unpack_from("<I", thin, offset + 8)[0]
            rewritten.append((offset + 8, offset + 16))
        elif cmd == LC_SEGMENT_64 and thin[offset + 8:offset + 24].rstrip(b"\0") == b"__LINKEDIT":
            rewritten += [(offset + 32, offset + 40), (offset + 48, offset + 56)]
    return dataoff, rewritten


def first_difference(a: bytes, b: bytes) -> int:
    """Where two equally long byte strings differ. They must differ."""
    return next(i for i in range(len(a)) if a[i] != b[i])


class PatchBundleTests(unittest.TestCase):
    def modded(self) -> Path:
        """`bundles.modded_bundle()`, or a skip when the dylib has not been built."""
        if not bundles.DYLIB.is_file():
            self.skipTest(f"{bundles.DYLIB} is missing")
        return bundles.modded_bundle()

    def test_add_load_dylib_appends_one_command(self):
        arm64 = bundles.slice(bundles.pristine_executable().read_bytes(), "arm64")
        out = patch_bundle.add_load_dylib(arm64, "@loader_path/libaalto2mod.dylib")
        self.assertEqual(len(out), len(arm64))
        n0, s0 = bundles.header(arm64); n1, s1 = bundles.header(out)
        self.assertEqual((n1, s1 - s0), (n0 + 1, 64))
        self.assertEqual(out[32:32 + s0], arm64[32:32 + s0])          # original commands untouched
        cmd = out[32 + s0:32 + s1]
        self.assertEqual(cmd[:8], bytes.fromhex("0c00000040000000"))
        self.assertEqual(cmd[24:24 + 34].rstrip(b"\0"), b"@loader_path/libaalto2mod.dylib")

    def test_other_slices_are_byte_identical(self):
        self.modded()
        pristine = bundles.slice(bundles.pristine_executable().read_bytes(), "x86_64")
        modded = bundles.slice(bundles.modded_executable().read_bytes(), "x86_64")
        limit, rewritten = fields_resigning_rewrites(pristine)
        self.assertGreaterEqual(len(modded), limit, "the modded x86_64 slice lost its signature")
        start = 0
        for lo, hi in sorted(rewritten) + [(limit, limit)]:
            kept_pristine, kept_modded = pristine[start:lo], modded[start:lo]
            if kept_pristine != kept_modded:
                at = start + first_difference(kept_pristine, kept_modded)
                self.fail(f"x86_64 byte {at:#x} changed by re-signing: "
                          f"{pristine[at]:#04x} became {modded[at]:#04x}")
            start = hi

    def test_refuses_unknown_build(self):
        with tempfile.TemporaryDirectory() as scratch:
            scratch = Path(scratch)
            src = scratch / "unknown" / bundles.PRISTINE_BUNDLE.name
            shutil.copytree(bundles.pristine_bundle(), src, symlinks=True)
            executable = src / bundles.EXECUTABLE
            data = bytearray(executable.read_bytes())
            offset, size = bundles.fat_slices(data)["arm64"]
            data[offset + size // 2] ^= 0xFF       # one flipped byte inside the arm64 slice
            executable.write_bytes(data)

            out = scratch / "out" / bundles.PRISTINE_BUNDLE.name
            with self.assertRaises(patch_bundle.BuildMismatch):
                patch_bundle.patch_bundle(src, bundles.DYLIB, out)
            self.assertFalse(out.parent.exists(), "output was written for an unknown build")

    def test_patched_bundle_verifies(self):
        bundle = self.modded()
        verify = subprocess.run(["codesign", "--verify", "--deep", "--strict", str(bundle)],
                                capture_output=True, text=True)
        self.assertEqual(verify.returncode, 0, verify.stderr)
        executable = str(bundles.modded_executable())
        linked = subprocess.run(["otool", "-arch", "arm64", "-L", executable],
                                capture_output=True, text=True, check=True).stdout
        self.assertIn("@loader_path/libaalto2mod.dylib", linked)


if __name__ == "__main__":
    unittest.main()
