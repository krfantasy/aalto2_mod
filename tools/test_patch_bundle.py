"""Tests for the bundle patcher: the patched arm64 slice, the bundles it produces, what
a bundle is (the vendor's build, a modded one), and where the pristine copy under
build/ comes from."""

import os
import shutil
import struct
import subprocess
import sys
import tempfile
import time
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


def changed_x86_64_byte(pristine: bytes, other: bytes):
    """Where the x86_64 slices `pristine` and `other` differ outside the header fields
    re-signing rewrites (`fields_resigning_rewrites`), or None when they agree there.

    `other` is compared up to the pristine slice's code signature, where its code and
    data end. An `other` that lost its signature counts as changed, at that offset.
    """
    limit, rewritten = fields_resigning_rewrites(pristine)
    if len(other) < limit:
        return limit
    start = 0
    for lo, hi in sorted(rewritten) + [(limit, limit)]:
        if pristine[start:lo] != other[start:lo]:
            return start + first_difference(pristine[start:lo], other[start:lo])
        start = hi
    return None


def flipped_byte_copy(src: Path, dst: Path) -> None:
    """Copies bundle `src` to `dst` with one byte of the arm64 slice of its main
    executable inverted: a build that is neither the vendor's nor a modded one."""
    shutil.copytree(src, dst, symlinks=True)
    executable = dst / bundles.EXECUTABLE
    data = bytearray(executable.read_bytes())
    offset, size = bundles.fat_slices(data)["arm64"]
    data[offset + size // 2] ^= 0xFF       # one flipped byte inside the arm64 slice
    executable.write_bytes(data)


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
        limit, _ = fields_resigning_rewrites(pristine)
        self.assertGreaterEqual(len(modded), limit, "the modded x86_64 slice lost its signature")
        at = changed_x86_64_byte(pristine, modded)
        if at is not None:
            self.fail(f"x86_64 byte {at:#x} changed by re-signing: "
                      f"{pristine[at]:#04x} became {modded[at]:#04x}")

    def test_refuses_unknown_build(self):
        with tempfile.TemporaryDirectory() as scratch:
            scratch = Path(scratch)
            src = scratch / "unknown" / bundles.PRISTINE_BUNDLE.name
            flipped_byte_copy(bundles.pristine_bundle(), src)

            out = scratch / "out" / bundles.PRISTINE_BUNDLE.name
            with self.assertRaises(patch_bundle.BuildMismatch):
                patch_bundle.patch_bundle(src, bundles.DYLIB, out)
            self.assertFalse(out.parent.exists(), "output was written for an unknown build")

    def test_refuses_an_out_that_is_the_vendors_bundle(self):
        """The vendor's bundle is never written to, wherever `out` points at one: at the
        path the bundle is patched from, or at another path where a bundle with the
        vendor's binary lies. The patcher removes what is at `out` before it moves its
        own bundle there, so this has to be refused before anything is written."""
        with tempfile.TemporaryDirectory() as scratch:
            scratch = Path(scratch)
            src = scratch / "from" / bundles.PRISTINE_BUNDLE.name
            shutil.copytree(bundles.pristine_bundle(), src, symlinks=True)
            out = scratch / "to" / bundles.PRISTINE_BUNDLE.name
            shutil.copytree(bundles.pristine_bundle(), out, symlinks=True)
            names = sorted(path.name for path in scratch.iterdir())

            # Another path, with the vendor's bundle on it.
            with self.assertRaises(patch_bundle.PristineOutput) as refused:
                patch_bundle.patch_bundle(src, bundles.DYLIB, out)
            self.assertIn(str(out), str(refused.exception))
            # The same path as the bundle that is patched.
            with self.assertRaises(patch_bundle.PristineOutput):
                patch_bundle.patch_bundle(src, bundles.DYLIB, src)

            # Both bundles are the vendor's still, and nothing was left beside them.
            self.assertEqual(patch_bundle.classify(src), patch_bundle.VENDOR)
            self.assertEqual(patch_bundle.classify(out), patch_bundle.VENDOR)
            self.assertEqual(sorted(path.name for path in scratch.iterdir()), names)
            self.assertEqual(sorted(path.name for path in src.parent.iterdir()),
                             [bundles.PRISTINE_BUNDLE.name])
            self.assertEqual(sorted(path.name for path in out.parent.iterdir()),
                             [bundles.PRISTINE_BUNDLE.name])
            self.assertFalse((src / bundles.EXECUTABLE.parent / bundles.DYLIB_NAME).exists())
            self.assertFalse((out / bundles.EXECUTABLE.parent / bundles.DYLIB_NAME).exists())

    def test_classify_names_the_vendors_build_and_a_modded_one(self):
        """What the install and restore scripts go by: the vendor's build by the SHA-256
        of its whole binary, a modded bundle by the load command its arm64 slice gained."""
        self.assertEqual(patch_bundle.classify(bundles.pristine_bundle()), patch_bundle.VENDOR)
        self.assertEqual(patch_bundle.classify(self.modded()), patch_bundle.MODDED)

    def test_classify_refuses_to_name_anything_else(self):
        with tempfile.TemporaryDirectory() as scratch:
            scratch = Path(scratch)
            unknown = scratch / "unknown" / bundles.PRISTINE_BUNDLE.name
            flipped_byte_copy(bundles.pristine_bundle(), unknown)
            self.assertEqual(patch_bundle.classify(unknown), patch_bundle.UNKNOWN)

            # The dylib lying beside a vendor binary does not make it modded: only the
            # load command does.
            stray = scratch / "stray" / bundles.PRISTINE_BUNDLE.name
            shutil.copytree(bundles.pristine_bundle(), stray, symlinks=True)
            shutil.copy2(bundles.DYLIB, stray / bundles.EXECUTABLE.parent / bundles.DYLIB_NAME)
            self.assertEqual(patch_bundle.classify(stray), patch_bundle.VENDOR)

            # There, but no executable to read: not a bundle the scripts may replace.
            empty = scratch / "empty" / bundles.PRISTINE_BUNDLE.name
            empty.mkdir(parents=True)
            self.assertEqual(patch_bundle.classify(empty), patch_bundle.UNKNOWN)
            file = scratch / "file.vst3"
            file.write_bytes(b"not a bundle")
            self.assertEqual(patch_bundle.classify(file), patch_bundle.UNKNOWN)

    def test_classify_says_missing_where_nothing_is(self):
        with tempfile.TemporaryDirectory() as scratch:
            self.assertEqual(patch_bundle.classify(Path(scratch) / "Aalto 2.vst3"),
                             patch_bundle.MISSING)

    def classify_broken(self, break_it):
        """What `python3 tools/bundles.py classify` answers, as (exit code, stdout,
        stderr), for a copy of the pristine bundle whose executable `break_it` has
        changed in place; it is given the bytes and the offset of the arm64 slice. The
        command runs in a process of its own, with a timeout: a hang shows as a failure
        here and not as a test run that never returns."""
        with tempfile.TemporaryDirectory() as scratch:
            broken = Path(scratch) / "broken" / bundles.PRISTINE_BUNDLE.name
            shutil.copytree(bundles.pristine_bundle(), broken, symlinks=True)
            executable = broken / bundles.EXECUTABLE
            data = bytearray(executable.read_bytes())
            break_it(data, bundles.fat_slices(data)["arm64"][0])
            executable.write_bytes(data)
            command = [sys.executable, str(bundles.ROOT / "tools" / "bundles.py"),
                       "classify", str(broken)]
            started = time.monotonic()
            answer = subprocess.run(command, capture_output=True, text=True, timeout=30)
            self.assertLess(time.monotonic() - started, 10,
                            "classify was kept busy by a corrupted slice")
            return answer.returncode, answer.stdout, answer.stderr

    def test_classify_is_not_kept_busy_by_a_corrupted_slice(self):
        """A bundle in a plugin folder can hold any bytes. A load command list that does
        not end, a command of size zero, a command longer than the list, half a file:
        each is unknown, and answered at once."""
        def endless_list(data, offset):          # four billion commands, past the end of the file
            struct.pack_into("<II", data, offset + 16, 0xFFFFFFFF, 0xFFFFFFF0)
        def zero_sized_command(data, offset):    # a load command of size zero, four billion
            struct.pack_into("<II", data, offset + 16, 0xFFFFFFFF, 0x1000)
            struct.pack_into("<II", data, offset + 32, 0xC, 0)
        def command_past_its_list(data, offset):  # a first command longer than the list
            struct.pack_into("<II", data, offset + 32, 0xC, 0x2000)
        def half_the_file(data, offset):
            del data[len(data) // 2:]
        for break_it in (endless_list, zero_sized_command, command_past_its_list, half_the_file):
            with self.subTest(break_it.__name__):
                code, out, err = self.classify_broken(break_it)
                self.assertEqual((code, out), (0, patch_bundle.UNKNOWN + "\n"), err)

    def test_patched_bundle_verifies(self):
        bundle = self.modded()
        verify = subprocess.run(["codesign", "--verify", "--deep", "--strict", str(bundle)],
                                capture_output=True, text=True)
        self.assertEqual(verify.returncode, 0, verify.stderr)
        executable = str(bundles.modded_executable())
        linked = subprocess.run(["otool", "-arch", "arm64", "-L", executable],
                                capture_output=True, text=True, check=True).stdout
        self.assertIn("@loader_path/libaalto2mod.dylib", linked)


class ModdedBundleFreshnessTests(unittest.TestCase):
    """`bundles.modded_bundle()`, redirected to a scratch output: it is rebuilt when a
    patcher source changes or when its recorded bytes no longer match, not only when a
    timestamp says so."""

    def setUp(self) -> None:
        if not bundles.DYLIB.is_file():
            self.skipTest(f"{bundles.DYLIB} is missing")
        self._scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self._scratch.cleanup)
        scratch = Path(self._scratch.name)
        self.out = scratch / "build" / "modded" / bundles.PRISTINE_BUNDLE.name
        self.extra_source = scratch / "patcher_recipe.py"
        self.extra_source.write_text("# patcher recipe, version one\n")
        saved = {
            "MODDED_BUNDLE": bundles.MODDED_BUNDLE,
            "PATCHER_SOURCES": bundles.PATCHER_SOURCES,
        }
        self.addCleanup(lambda: [setattr(bundles, name, value) for name, value in saved.items()])
        bundles.MODDED_BUNDLE = self.out
        bundles.PATCHER_SOURCES = (*bundles.PATCHER_SOURCES, self.extra_source)

    def test_a_changed_patcher_source_rebuilds_even_when_dates_would_not(self):
        bundle = bundles.modded_bundle()
        executable = bundle / bundles.EXECUTABLE
        stamp = bundles._stamp_path(bundle)
        self.assertTrue(stamp.is_file())
        self.assertEqual(patch_bundle.classify(bundle), patch_bundle.MODDED)
        # An old mtime-only check would skip the rebuild: the executable is newer than
        # the dylib. Give the stamp an old date so a rewrite is observable.
        future = time.time() + 3600
        os.utime(executable, (future, future))
        os.utime(stamp, (1_000_000_000, 1_000_000_000))
        old_stamp_mtime = stamp.stat().st_mtime_ns

        self.extra_source.write_text("# patcher recipe, version two\n")
        rebuilt = bundles.modded_bundle()

        self.assertEqual(rebuilt, bundle)
        self.assertGreater(stamp.stat().st_mtime_ns, old_stamp_mtime)
        self.assertEqual(
            (bundle / bundles.EXECUTABLE.parent / bundles.DYLIB_NAME).read_bytes(),
            bundles.DYLIB.read_bytes(),
        )
        self.assertEqual(patch_bundle.classify(bundle), patch_bundle.MODDED)

    def test_recorded_output_bytes_that_change_are_rebuilt(self):
        bundle = bundles.modded_bundle()
        inside_dylib = bundle / bundles.EXECUTABLE.parent / bundles.DYLIB_NAME
        original = inside_dylib.read_bytes()
        stamp = bundles._stamp_path(bundle)
        stamp.write_text("not a stamp\n")
        inside_dylib.write_bytes(b"damaged dylib")
        os.utime(bundle / bundles.EXECUTABLE, (time.time() + 3600, time.time() + 3600))

        rebuilt = bundles.modded_bundle()

        self.assertEqual(rebuilt, bundle)
        self.assertEqual(inside_dylib.read_bytes(), original)
        self.assertEqual(patch_bundle.classify(bundle), patch_bundle.MODDED)
        self.assertTrue(bundles._modded_bundle_is_current(bundle))

    def test_a_deeply_nested_stamp_is_treated_as_malformed_and_rebuilt(self):
        bundle = bundles.modded_bundle()
        stamp = bundles._stamp_path(bundle)
        stamp.write_text("[" * 2000 + "]" * 2000)
        os.utime(bundle / bundles.EXECUTABLE, (time.time() + 3600, time.time() + 3600))

        rebuilt = bundles.modded_bundle()

        self.assertEqual(rebuilt, bundle)
        self.assertEqual(patch_bundle.classify(bundle), patch_bundle.MODDED)
        self.assertTrue(bundles._modded_bundle_is_current(bundle))


class PristineSourceTests(unittest.TestCase):
    """Where a missing build/pristine is copied from: backup/Aalto 2.vst3.orig once
    that exists, otherwise the installed bundle.

    After the first install the installed bundle is the modded one, so from then on only
    the backup is the vendor's. A backup that is not the vendor's build is refused, not
    skipped: the backup is what restore_original.sh restores from, and a broken one must
    be heard of, not quietly worked around.
    """

    def setUp(self) -> None:
        self._scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self._scratch.cleanup)
        scratch = Path(self._scratch.name)
        if not bundles.DYLIB.is_file():
            self.skipTest(f"{bundles.DYLIB} is missing")
        # The real bundles first: with PRISTINE_COPY redirected below, pristine_bundle()
        # would make its copy from the temporary "installed bundle".
        self.pristine = bundles.pristine_bundle()
        self.modded = bundles.modded_bundle()
        self.installed = scratch / "Library" / bundles.PRISTINE_BUNDLE.name
        self.backup = scratch / "backup" / "Aalto 2.vst3.orig"
        self.copy = scratch / "build" / "pristine" / bundles.PRISTINE_BUNDLE.name
        for name, value in (("PRISTINE_BUNDLE", self.installed), ("BACKUP", self.backup),
                            ("PRISTINE_COPY", self.copy)):
            self.addCleanup(setattr, bundles, name, getattr(bundles, name))
            setattr(bundles, name, value)

    def test_without_a_backup_the_installed_bundle_is_the_source(self):
        shutil.copytree(self.pristine, self.installed, symlinks=True)
        self.assertEqual(bundles.pristine_source(), self.installed)
        self.assertEqual(bundles.pristine_bundle(), self.copy)
        patch_bundle.read_build(self.copy)        # raises unless it is the vendor's build

    def test_with_a_backup_the_backup_is_the_source(self):
        shutil.copytree(self.pristine, self.backup, symlinks=True)
        # What the plugin folder holds once the mod is installed. read_build refuses it,
        # so a pristine copy could not be made from there.
        shutil.copytree(self.modded, self.installed, symlinks=True)
        self.assertEqual(bundles.pristine_source(), self.backup)
        self.assertEqual(bundles.pristine_bundle(), self.copy)
        patch_bundle.read_build(self.copy)

    def test_a_backup_that_is_not_the_vendors_build_is_refused(self):
        shutil.copytree(self.pristine, self.installed, symlinks=True)    # a good bundle: not used
        flipped_byte_copy(self.pristine, self.backup)
        self.assertEqual(bundles.pristine_source(), self.backup)
        with self.assertRaises(patch_bundle.BuildMismatch) as refused:
            bundles.pristine_bundle()
        self.assertIn(str(self.backup / bundles.EXECUTABLE), str(refused.exception))
        self.assertFalse(self.copy.exists(), "a pristine copy was made beside a refused backup")


if __name__ == "__main__":
    unittest.main()
