"""Tests for tools/install_mod.sh and tools/restore_original.sh, on temporary folders only.

Each test gets its own "plugin folder" and its own "backup folder", both temporary and
both passed to the scripts through the environment (AALTO2MOD_INSTALL_DIR,
AALTO2MOD_BACKUP_DIR). Nothing here starts either script without them, so nothing comes
near /Library/Audio/Plug-Ins/VST3 or the repository's backup/. The scripts ask before
they touch the real plugin folder and read the answer from the terminal; every run here
has no terminal to read (stdin is /dev/null), so a script that asked would stop.

A stand-in for sudo comes first on the PATH. One variant records the call and fails, so
a run that tried to use sudo on these writable folders would fail in the test instead of
asking for a password; the other runs the command as it is, for the case that root is
needed but not to be had. A test can put a stand-in for ditto, mv, cmp or shasum there
too, to make one step of a run fail, or to make a leftover of a former run appear in the
middle of one.
"""

import hashlib
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

from tools import bundles, patch_bundle
from tools.test_patch_bundle import changed_x86_64_byte, flipped_byte_copy

ROOT = Path(__file__).resolve().parent.parent
BUNDLE = "Aalto 2.vst3"
EXECUTABLE = Path("Contents/MacOS/Aalto 2")
MACOS = Path("Contents/MacOS")
BACKUP = "Aalto 2.vst3.orig"
BACKUP_NEW = BACKUP + ".aalto2mod-new"     # the temporary name of the backup copy

# The stand-ins. The ones for sudo record their arguments in sudo.log beside themselves.
SUDO_FAIL = """#!/bin/sh
printf '%s\\n' "$*" >> "$(dirname "$0")/sudo.log"
exit 97
"""
SUDO_RUN = """#!/bin/sh
printf '%s\\n' "$*" >> "$(dirname "$0")/sudo.log"
[ "$1" = -v ] && exit 0
exec "$@"
"""
# A copy as ditto makes it, except that the executable is missing when the copy goes
# into the plugin folder.
DITTO_INCOMPLETE = """#!/bin/sh
/usr/bin/ditto "$@" || exit $?
case "$2" in "$AALTO2MOD_INSTALL_DIR"/*) rm -f "$2/Contents/MacOS/Aalto 2" ;; esac
"""
# A copy as ditto makes it, except that the executable is missing when the copy goes
# into the backup folder.
DITTO_INCOMPLETE_INTO_BACKUP = """#!/bin/sh
/usr/bin/ditto "$@" || exit $?
case "$2" in "$AALTO2MOD_BACKUP_DIR"/*) rm -f "$2/Contents/MacOS/Aalto 2" ;; esac
"""
# ditto as it is, and after it a leftover backup copy lies in the backup folder: put
# there while the run is on, so it is not anything the run refused over at its start.
DITTO_AND_A_LEFTOVER_APPEARS = """#!/bin/sh
/usr/bin/ditto "$@" || exit $?
mkdir -p "$AALTO2MOD_BACKUP_DIR/Aalto 2.vst3.orig.aalto2mod-new/Contents"
"""
# mv as it is, except that it refuses the second rename of the exchange: the one that
# moves the copy to the bundle's name. The backup copy's move, to the name ending in
# .orig, is not that one and goes through.
MV_REFUSES_SECOND_RENAME = """#!/bin/sh
dir=${AALTO2MOD_INSTALL_DIR%/}
case "$1" in *.aalto2mod-new)
    case "$2" in "$dir"/"Aalto 2.vst3") echo "the second rename refused" >&2; exit 1 ;; esac ;;
esac
exec /bin/mv "$@"
"""
# mv as it is, except that it refuses the first rename of the exchange: the one that
# moves the previous bundle aside.
MV_REFUSES_FIRST_RENAME = """#!/bin/sh
dir=${AALTO2MOD_INSTALL_DIR%/}
case "$2" in "$dir"/"Aalto 2.vst3.aalto2mod-old") echo "the first rename refused" >&2; exit 1 ;; esac
exec /bin/mv "$@"
"""
# mv as it is, except that it refuses to move the backup copy to the backup's place.
MV_REFUSES_THE_BACKUP_MOVE = """#!/bin/sh
case "$1" in *.orig.aalto2mod-new) echo "the backup's move refused" >&2; exit 1 ;; esac
exec /bin/mv "$@"
"""
# rm as it is, except that it refuses to remove the temporary copy in the plugin folder.
RM_REFUSES_THE_COPY = """#!/bin/sh
case "$*" in *"Aalto 2.vst3.aalto2mod-new"*) echo "the copy could not be removed" >&2; exit 1 ;; esac
exec /bin/rm "$@"
"""
# cmp as it is, except that the dylib inside build/modded is never the built one. Each
# call is recorded in cmp.log beside the stand-in, arguments on one line.
CMP_DYLIB_DIFFERS = """#!/bin/sh
echo "cmp $*" >> "$(dirname "$0")/cmp.log"
case "$2" in *libaalto2mod.dylib) echo "the dylib inside the bundle differs" >&2; exit 1 ;; esac
exec /usr/bin/cmp "$@"
"""
# shasum as it is, except that it cannot read the file: no hash can be computed.
SHASUM_FAILS = """#!/bin/sh
echo "shasum: $2: could not be read" >&2
exit 1
"""

NEITHER = "is neither the vendor's Aalto 2 2.0.3 nor a modded one"


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


class ScriptTests(unittest.TestCase):
    def setUp(self) -> None:
        self._scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self._scratch.cleanup)
        self.root = Path(self._scratch.name)
        # A space in each name: the scripts must quote what they are given.
        self.folder = self.root / "plugin folder"
        self.backup_dir = self.root / "backup folder"
        self.target = self.folder / BUNDLE
        self.backup = self.backup_dir / BACKUP
        self.backup_new = self.backup_dir / BACKUP_NEW
        self.old = self.folder / (BUNDLE + ".aalto2mod-old")
        self.modded_target = self.folder / "Aalto 2 Modded.vst3"
        self.bin = self.root / "bin"
        self.bin.mkdir()
        for name, text in (("fail", SUDO_FAIL), ("run", SUDO_RUN)):
            stand_in = self.root / f"sudo-{name}"
            stand_in.mkdir()
            (stand_in / "sudo").write_text(text)
            (stand_in / "sudo").chmod(0o755)

    # ---- Running the scripts and looking at what they left -------------------------------

    def stand_in(self, name: str, text: str) -> None:
        """Puts a stand-in for the command `name` first on the PATH of the runs to come."""
        (self.bin / name).write_text(text)
        (self.bin / name).chmod(0o755)

    def run_script(self, name: str, sudo: str = "fail"):
        """Runs tools/`name` on this test's folders. `sudo` picks the stand-in for sudo
        that comes first on the PATH. The result has an `output` of stdout then stderr."""
        env = {key: value for key, value in os.environ.items() if not key.startswith("AALTO2MOD_")}
        env["AALTO2MOD_INSTALL_DIR"] = str(self.folder)
        env["AALTO2MOD_BACKUP_DIR"] = str(self.backup_dir)
        env["PATH"] = os.pathsep.join([str(self.bin), str(self.root / f"sudo-{sudo}"),
                                       env.get("PATH", os.defpath)])
        run = subprocess.run([str(ROOT / "tools" / name)], env=env, stdin=subprocess.DEVNULL,
                             capture_output=True, text=True, timeout=600)
        run.output = run.stdout + run.stderr
        return run

    def install(self, sudo: str = "fail"):
        return self.run_script("install_mod.sh", sudo)

    def restore(self, sudo: str = "fail"):
        return self.run_script("restore_original.sh", sudo)

    def put(self, what: str) -> None:
        """A copy in the plugin folder: of the pristine bundle ("vendor") or of the
        modded one ("modded")."""
        source = {"vendor": bundles.pristine_bundle(), "modded": bundles.modded_bundle()}[what]
        shutil.copytree(source, self.target, symlinks=True)

    def put_unknown(self) -> None:
        """A bundle that is neither the vendor's build nor a modded one."""
        flipped_byte_copy(bundles.pristine_bundle(), self.target)

    def put_user_target(self, what: str) -> None:
        """A copy of the pristine bundle ("vendor") or the modded one ("modded") at
        the name tools/install.sh installs under."""
        source = {"vendor": bundles.pristine_bundle(), "modded": bundles.modded_bundle()}[what]
        shutil.copytree(source, self.modded_target, symlinks=True)

    def put_user_target_unknown(self) -> None:
        """A bundle that is neither the vendor's build nor a modded one, at the name
        tools/install.sh installs under."""
        flipped_byte_copy(bundles.pristine_bundle(), self.modded_target)

    def install_user(self):
        return self.run_script("install.sh")

    def put_backup_leftover(self) -> Path:
        """What an install that stopped while it copied the backup leaves behind: an
        incomplete copy under the temporary name, in the backup folder."""
        (self.backup_new / "Contents").mkdir(parents=True)
        (self.backup_new / "Contents" / "part of a copy").write_bytes(b"\0" * 4096)
        return self.backup_new

    def put_plugin_leftover(self, suffix: str) -> Path:
        """A temporary name a stopped run left in the plugin folder."""
        leftover = self.folder / (BUNDLE + suffix)
        leftover.mkdir()
        (leftover / "part of a bundle").write_bytes(b"\0" * 128)
        return leftover

    def make_read_only(self, path: Path) -> None:
        """`path` cannot be changed or removed by the user any more, as a root-owned
        folder cannot: the scripts then need root rights."""
        self.addCleanup(path.chmod, 0o755)     # registered after the scratch: runs before it
        path.chmod(0o555)

    def tree(self, folder: Path) -> dict[str, str]:
        """Every file under `folder` with the SHA-256 of its bytes, by path relative to
        `folder`.

        A digest, not the bytes: a comparison that fails then says which file differs,
        in a line. With the bytes it would print the bundles, 19 MB each, and take
        minutes over it.
        """
        return {str(path.relative_to(folder)): sha256(path)
                for path in folder.rglob("*") if path.is_file()}

    def names(self, folder: Path) -> list[str]:
        return sorted(path.name for path in folder.iterdir())

    def sudo_calls(self, sudo: str = "fail") -> list[str]:
        log = self.root / f"sudo-{sudo}" / "sudo.log"
        return log.read_text().splitlines() if log.exists() else []

    # ---- Install -------------------------------------------------------------

    def test_install_replaces_the_vendor_bundle_by_the_modded_one(self):
        self.put("vendor")
        self.assertEqual(sha256(self.target / EXECUTABLE), bundles.WHOLE_SHA256)
        run = self.install()
        self.assertEqual(run.returncode, 0, run.output)

        # The mod's dylib is inside, the one that was built.
        self.assertEqual((self.target / MACOS / bundles.DYLIB_NAME).read_bytes(),
                         bundles.DYLIB.read_bytes())
        # The arm64 slice differs from the vendor's; the x86_64 slice is the vendor's
        # still, outside the header fields re-signing rewrites.
        vendor = bundles.slice((bundles.pristine_bundle() / EXECUTABLE).read_bytes(), "x86_64")
        installed = (self.target / EXECUTABLE).read_bytes()
        self.assertNotEqual(bundles.slice(installed, "arm64"),
                            bundles.slice((bundles.pristine_bundle() / EXECUTABLE).read_bytes(),
                                          "arm64"))
        self.assertIsNone(changed_x86_64_byte(vendor, bundles.slice(installed, "x86_64")))
        # What is installed is exactly what build/modded holds.
        self.assertEqual(installed, (bundles.modded_bundle() / EXECUTABLE).read_bytes())

        # The script prints the SHA-256 of what it installed and how to undo it.
        self.assertIn(sha256(self.target / EXECUTABLE), run.stdout)
        self.assertIn("restore_original.sh", run.stdout)
        # The vendor's bundle is kept, and nothing else is left in the folder.
        self.assertEqual(sha256(self.backup / EXECUTABLE), bundles.WHOLE_SHA256)
        self.assertEqual(self.names(self.folder), [BUNDLE])
        # The folder is the user's own: sudo was never asked for.
        self.assertEqual(self.sudo_calls(), [])

    def test_a_second_install_over_the_modded_bundle_is_accepted(self):
        self.put("vendor")
        self.assertEqual(self.install().returncode, 0)
        kept = (self.backup.stat().st_ino, (self.backup / EXECUTABLE).stat().st_mtime_ns)
        # What tells the bundle that is in place from the copy the next run makes.
        (self.target / "Contents" / "from the first install").write_bytes(b"")
        run = self.install()
        self.assertEqual(run.returncode, 0, run.output)
        self.assertFalse((self.target / "Contents" / "from the first install").exists(),
                         "the second install left the first bundle in place")
        self.assertEqual(patch_bundle.classify(self.target), patch_bundle.MODDED)
        # The backup is verified, not made again.
        self.assertEqual((self.backup.stat().st_ino, (self.backup / EXECUTABLE).stat().st_mtime_ns),
                         kept)
        self.assertEqual(sha256(self.backup / EXECUTABLE), bundles.WHOLE_SHA256)
        self.assertEqual(self.names(self.folder), [BUNDLE])
        self.assertEqual(self.sudo_calls(), [])

    def test_install_over_a_bundle_that_is_neither_the_vendors_nor_a_modded_one_is_refused(self):
        self.put_unknown()
        before = self.tree(self.folder)
        run = self.install()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn(NEITHER, run.output)
        self.assertIn(str(self.target), run.output)
        self.assertEqual(self.tree(self.folder), before, "the unknown bundle was changed")
        self.assertFalse(self.backup.exists())
        self.assertEqual(self.sudo_calls(), [])

    def test_install_over_a_modded_bundle_is_refused_while_there_is_no_backup(self):
        """Without the vendor's bundle nowhere to restore from, a new install would be one
        that restore_original.sh could not undo."""
        self.put("modded")
        before = self.tree(self.folder)
        run = self.install()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("no backup", run.output)
        self.assertIn(str(self.backup), run.output)
        self.assertEqual(self.tree(self.folder), before)
        self.assertEqual(self.sudo_calls(), [])

    def test_install_over_a_backup_that_is_not_the_vendors_build_is_refused(self):
        self.put("vendor")
        flipped_byte_copy(bundles.pristine_bundle(), self.backup)
        before, kept = self.tree(self.folder), self.tree(self.backup)
        run = self.install()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn(str(self.backup), run.output)
        self.assertIn("never overwrites", run.output)
        self.assertEqual(self.tree(self.folder), before)
        self.assertEqual(self.tree(self.backup), kept, "the backup was overwritten")
        self.assertNotEqual(sha256(self.backup / EXECUTABLE), bundles.WHOLE_SHA256)
        self.assertEqual(self.sudo_calls(), [])

    def test_install_into_an_empty_folder_makes_no_backup_and_says_so(self):
        self.folder.mkdir()
        run = self.install()
        self.assertEqual(run.returncode, 0, run.output)
        self.assertEqual((self.target / EXECUTABLE).read_bytes(),
                         (bundles.modded_bundle() / EXECUTABLE).read_bytes())
        self.assertFalse(self.backup.exists())
        self.assertIn("no backup is made", run.output)
        self.assertEqual(self.names(self.folder), [BUNDLE])

    # ---- tools/install.sh: the user's own plugin folder ----------------------------

    def test_install_sh_puts_the_modded_bundle_beside_the_vendor_bundle_in_the_user_folder(self):
        self.folder.mkdir()
        self.put("vendor")
        vendor_before = self.tree(self.target)
        run = self.install_user()
        self.assertEqual(run.returncode, 0, run.output)
        self.assertEqual(self.names(self.folder), sorted([BUNDLE, "Aalto 2 Modded.vst3"]))
        self.assertEqual(patch_bundle.classify(self.modded_target), patch_bundle.MODDED)
        self.assertEqual((self.modded_target / EXECUTABLE).read_bytes(),
                         (bundles.modded_bundle() / EXECUTABLE).read_bytes())
        self.assertEqual((self.modded_target / MACOS / bundles.DYLIB_NAME).read_bytes(),
                         bundles.DYLIB.read_bytes())
        self.assertEqual(self.tree(self.target), vendor_before,
                         "the vendor's bundle in the user folder was changed")
        digest = sha256(self.modded_target / EXECUTABLE)
        self.assertIn(digest, run.stdout)
        self.assertIn(str(self.modded_target), run.stdout)
        self.assertIn("rm -rf", run.stdout)
        self.assertFalse((self.folder / "Aalto 2 Modded.vst3.aalto2mod-new").exists())
        self.assertFalse((self.folder / "Aalto 2 Modded.vst3.aalto2mod-old").exists())
        self.assertEqual(self.sudo_calls(), [])
        self.assertFalse(self.backup_dir.exists(), "a backup was made for a user-folder install")

    def test_install_sh_creates_the_user_plugin_folder_when_it_is_missing(self):
        self.assertFalse(self.folder.exists())
        run = self.install_user()
        self.assertEqual(run.returncode, 0, run.output)
        self.assertTrue(self.folder.is_dir())
        self.assertEqual(self.names(self.folder), ["Aalto 2 Modded.vst3"])
        self.assertEqual(patch_bundle.classify(self.modded_target), patch_bundle.MODDED)
        self.assertEqual((self.modded_target / EXECUTABLE).read_bytes(),
                         (bundles.modded_bundle() / EXECUTABLE).read_bytes())
        self.assertEqual(self.sudo_calls(), [])
        self.assertFalse(self.backup_dir.exists())

    def test_install_sh_replaces_an_older_modded_copy(self):
        self.folder.mkdir()
        self.put_user_target("modded")
        marker = self.modded_target / "Contents" / "from an older install"
        marker.write_bytes(b"an old copy")
        damaged = self.modded_target / MACOS / bundles.DYLIB_NAME
        damaged.write_bytes(b"an older dylib")
        run = self.install_user()
        self.assertEqual(run.returncode, 0, run.output)
        self.assertFalse(marker.exists(), "the older modded copy was left in place")
        self.assertEqual(self.names(self.folder), ["Aalto 2 Modded.vst3"])
        self.assertEqual(damaged.read_bytes(), bundles.DYLIB.read_bytes())
        self.assertEqual(patch_bundle.classify(self.modded_target), patch_bundle.MODDED)
        self.assertEqual(self.sudo_calls(), [])

    def test_install_sh_refuses_anything_else_at_the_modded_name(self):
        self.folder.mkdir()
        self.put_user_target_unknown()
        before = self.tree(self.folder)
        run = self.install_user()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn(str(self.modded_target), run.output)
        self.assertIn("Nothing was changed", run.output)
        self.assertEqual(self.tree(self.folder), before)
        self.assertEqual(self.sudo_calls(), [])

    def test_install_sh_refuses_over_a_leftover_from_a_stopped_run(self):
        self.folder.mkdir()
        leftover = self.folder / "Aalto 2 Modded.vst3.aalto2mod-new"
        leftover.mkdir()
        (leftover / "part of a copy").write_bytes(b"\0" * 128)
        before = self.tree(self.folder)
        run = self.install_user()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("former run", run.output)
        self.assertIn(str(leftover), run.output)
        self.assertEqual(self.tree(self.folder), before)
        self.assertEqual(self.sudo_calls(), [])

    def test_install_sh_refuses_when_the_dylib_inside_build_modded_is_not_the_built_one(self):
        self.folder.mkdir()
        self.stand_in("cmp", CMP_DYLIB_DIFFERS)
        run = self.install_user()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("is not the one that was built", run.output)
        self.assertEqual(self.names(self.folder), [])
        self.assertFalse(self.modded_target.exists())
        self.assertEqual(self.sudo_calls(), [])

    def test_install_sh_defaults_to_the_home_plugin_folder(self):
        home = self.root / "home"
        env = {key: value for key, value in os.environ.items() if not key.startswith("AALTO2MOD_")}
        env["HOME"] = str(home)
        env["PATH"] = os.pathsep.join([str(self.root / "sudo-fail"),
                                        env.get("PATH", os.defpath)])
        run = subprocess.run([str(ROOT / "tools" / "install.sh")], env=env,
                             stdin=subprocess.DEVNULL, capture_output=True, text=True,
                             timeout=600)
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        target = home / "Library" / "Audio" / "Plug-Ins" / "VST3" / "Aalto 2 Modded.vst3"
        self.assertEqual(patch_bundle.classify(target), patch_bundle.MODDED)
        self.assertEqual((target / EXECUTABLE).read_bytes(),
                         (bundles.modded_bundle() / EXECUTABLE).read_bytes())
        self.assertIn(str(target), run.stdout)
        self.assertEqual(self.sudo_calls(), [])

    def test_install_does_not_start_over_what_a_former_run_left_behind(self):
        self.put("vendor")
        self.old.mkdir()
        (self.old / "kept").write_bytes(b"a bundle a former run moved aside")
        before = self.tree(self.folder)
        run = self.install()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn(str(self.old), run.output)
        self.assertEqual(self.tree(self.folder), before)
        self.assertEqual(self.sudo_calls(), [])

    def test_sudo_is_asked_for_first_when_the_old_bundle_is_not_the_users_to_remove(self):
        """The vendor's bundle in /Library is root's: the user can move it aside but not
        remove it. Read-only folders stand in for that. The password is asked for before
        anything changes, so a sudo that does not succeed leaves everything as it was."""
        self.put("vendor")
        self.make_read_only(self.target / MACOS)
        run = self.install(sudo="fail")
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("sudo", run.output)
        self.assertIn("Nothing was changed", run.output)
        self.assertEqual(sha256(self.target / EXECUTABLE), bundles.WHOLE_SHA256)
        self.assertEqual(self.names(self.folder), [BUNDLE])
        self.assertFalse(self.backup.exists())
        self.assertEqual(self.sudo_calls("fail"), ["-v"])

    def test_the_mod_is_installed_when_the_old_bundle_cannot_be_removed(self):
        """After the exchange the previous bundle is only in the way: its removal is the
        last step, and a failure there is reported with the mod in place."""
        self.put("vendor")
        self.make_read_only(self.target / MACOS)
        run = self.install(sudo="run")
        self.assertNotEqual(run.returncode, 0)
        self.assertEqual((self.target / EXECUTABLE).read_bytes(),
                         (bundles.modded_bundle() / EXECUTABLE).read_bytes())
        # The previous bundle stays beside it under the temporary name, complete enough
        # to be told from its binary, and the script says where it is.
        self.assertEqual(sha256(self.old / EXECUTABLE), bundles.WHOLE_SHA256)
        self.assertIn(str(self.old), run.output)
        self.assertEqual(sha256(self.backup / EXECUTABLE), bundles.WHOLE_SHA256)
        # Root was asked for once, first, and then used for every step of the exchange.
        self.assertEqual(self.sudo_calls("run")[0], "-v")
        self.assertEqual(self.sudo_calls("run")[-1], f"rm -rf {self.old}")

    # ---- Restore -------------------------------------------------------------

    def test_restore_puts_the_vendor_bundle_back_and_its_hash_check_passes(self):
        self.put("vendor")
        self.assertEqual(self.install().returncode, 0)
        run = self.restore()
        self.assertEqual(run.returncode, 0, run.output)
        self.assertEqual(sha256(self.target / EXECUTABLE), bundles.WHOLE_SHA256)
        self.assertIn(bundles.WHOLE_SHA256, run.stdout)
        # The whole bundle is the backup's, the mod's dylib included in what is gone.
        self.assertEqual(self.tree(self.target), self.tree(self.backup))
        self.assertFalse((self.target / MACOS / bundles.DYLIB_NAME).exists())
        self.assertEqual(self.names(self.folder), [BUNDLE])
        self.assertEqual(self.sudo_calls(), [])

    def test_restore_is_refused_when_the_backup_is_not_the_vendors_build(self):
        self.put("vendor")
        self.assertEqual(self.install().returncode, 0)
        executable = self.backup / EXECUTABLE
        data = bytearray(executable.read_bytes())
        data[-1] ^= 0xFF
        executable.write_bytes(data)
        before = self.tree(self.folder)
        run = self.restore()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn(str(self.backup), run.output)
        self.assertEqual(self.tree(self.folder), before, "the modded bundle was changed")
        self.assertEqual(self.sudo_calls(), [])

    def test_restore_is_refused_while_there_is_no_backup(self):
        self.put("modded")
        before = self.tree(self.folder)
        run = self.restore()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("no backup", run.output)
        self.assertIn(str(self.backup), run.output)
        self.assertEqual(self.tree(self.folder), before)

    def test_restore_is_refused_over_a_bundle_that_is_neither_the_vendors_nor_a_modded_one(self):
        self.put_unknown()
        shutil.copytree(bundles.pristine_bundle(), self.backup, symlinks=True)
        before = self.tree(self.folder)
        run = self.restore()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn(NEITHER, run.output)
        self.assertEqual(self.tree(self.folder), before)
        self.assertEqual(self.sudo_calls(), [])

    def test_restore_has_nothing_to_do_when_the_original_is_in_place(self):
        self.put("vendor")
        before = self.tree(self.folder)
        run = self.restore()
        self.assertEqual(run.returncode, 0, run.output)
        self.assertIn("already", run.output)
        self.assertIn(bundles.WHOLE_SHA256, run.stdout)
        self.assertEqual(self.tree(self.folder), before)
        self.assertEqual(self.sudo_calls(), [])

    def test_restore_with_nothing_to_do_reports_plugin_folder_leftovers(self):
        """Already restored is not a reason to pass over what a stopped run left beside
        the original: both temporary names in the plugin folder are refused and kept."""
        for suffix in (".aalto2mod-new", ".aalto2mod-old"):
            with self.subTest(suffix=suffix):
                if self.target.exists():
                    shutil.rmtree(self.target)
                self.put("vendor")
                leftover = self.put_plugin_leftover(suffix)
                before = self.tree(self.folder)
                run = self.restore()
                self.assertNotEqual(run.returncode, 0)
                self.assertIn("former run", run.output)
                self.assertIn(str(leftover), run.output)
                self.assertIn("Nothing was changed", run.output)
                self.assertEqual(self.tree(self.folder), before)
                self.assertEqual(self.sudo_calls(), [])
                shutil.rmtree(leftover)

    # ---- A step that fails ---------------------------------------------------

    def test_install_stops_when_its_copy_does_not_pass_the_check(self):
        """The copy is checked before anything moves. One that fails takes nothing with
        it: the folder is as it was, and the copy is gone."""
        self.put("vendor")
        before = self.tree(self.folder)
        self.stand_in("ditto", DITTO_INCOMPLETE)
        run = self.install()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("Nothing in the folder was changed", run.output)
        self.assertEqual(self.tree(self.folder), before)
        self.assertEqual(self.names(self.folder), [BUNDLE])
        # The backup was made just before, from the vendor's bundle itself, and is whole.
        self.assertEqual(sha256(self.backup / EXECUTABLE), bundles.WHOLE_SHA256)

    def test_restore_stops_when_its_copy_does_not_pass_the_check(self):
        self.put("vendor")
        self.assertEqual(self.install().returncode, 0)
        before = self.tree(self.folder)
        self.stand_in("ditto", DITTO_INCOMPLETE)
        run = self.restore()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("Nothing in the folder was changed", run.output)
        self.assertEqual(self.tree(self.folder), before)
        self.assertEqual(self.names(self.folder), [BUNDLE])

    def test_the_copy_is_removed_when_the_previous_bundle_cannot_be_moved_aside(self):
        """The first rename fails: nothing has moved yet, so the previous bundle is
        where it was, and the copy this run made is this run's to remove."""
        self.put("vendor")
        self.assertEqual(self.install().returncode, 0)
        before = self.tree(self.folder)
        self.stand_in("mv", MV_REFUSES_FIRST_RENAME)
        run = self.restore()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("could not be moved aside", run.output)
        self.assertIn("Nothing in the folder was changed", run.output)
        self.assertEqual(self.tree(self.folder), before)
        # Neither temporary name is left in the folder.
        self.assertEqual(self.names(self.folder), [BUNDLE])

    # ---- What is installed is the built dylib, and its hash can be said ------------------

    def test_install_refuses_when_the_dylib_inside_build_modded_is_not_the_built_one(self):
        """tools/bundles.py rebuilds build/modded when its content stamp does not match
        the built inputs. As a final guard the dylib inside the bundle is also compared
        with the built one byte for byte before anything is exchanged."""
        self.put("vendor")
        before = self.tree(self.folder)
        self.stand_in("cmp", CMP_DYLIB_DIFFERS)
        run = self.install()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn(str(bundles.MODDED_BUNDLE), run.output)
        self.assertIn("is not the one that was built", run.output)
        self.assertIn("Nothing was changed", run.output)
        self.assertEqual(self.tree(self.folder), before)
        self.assertEqual(self.names(self.folder), [BUNDLE])
        self.assertFalse(self.backup.exists(), "the backup was made before the check")
        self.assertEqual(self.sudo_calls(), [])
        # What was compared: the dylib inside build/modded with the built one, first.
        first = (self.bin / "cmp.log").read_text().splitlines()[0]
        self.assertEqual(first, "cmp -s "
                         f"{bundles.MODDED_BUNDLE / MACOS / bundles.DYLIB_NAME} {bundles.DYLIB}")

    def test_install_fails_when_the_hash_of_the_installed_binary_cannot_be_read(self):
        """The last line of an install is the hash of what it installed. A shasum that
        fails prints nothing, and an empty hash must not pass for one: the run fails and
        says so. The install itself is complete by then."""
        self.put("vendor")
        self.stand_in("shasum", SHASUM_FAILS)
        run = self.install()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("could not be computed", run.output)
        self.assertIn("could not be read", run.output)
        self.assertNotIn("SHA-256 of its binary: \n", run.stdout)
        self.assertEqual((self.target / EXECUTABLE).read_bytes(),
                         (bundles.modded_bundle() / EXECUTABLE).read_bytes())
        self.assertEqual(self.names(self.folder), [BUNDLE])

    def test_restore_with_nothing_to_do_fails_when_the_hash_cannot_be_read(self):
        """The same at the end of a restore that finds the original in place."""
        self.put("vendor")
        before = self.tree(self.folder)
        self.stand_in("shasum", SHASUM_FAILS)
        run = self.restore()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("could not be computed", run.output)
        self.assertNotIn("SHA-256 of its binary: \n", run.stdout)
        self.assertEqual(self.tree(self.folder), before)

    def test_the_previous_bundle_is_put_back_when_the_new_one_cannot_be_moved_in_place(self):
        """The one moment without a bundle in the folder is between the two renames. A
        run that stops there puts the previous bundle back and says so."""
        self.put("vendor")
        self.assertEqual(self.install().returncode, 0)
        before = self.tree(self.folder)
        self.stand_in("mv", MV_REFUSES_SECOND_RENAME)
        run = self.restore()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("could not be moved into place", run.output)
        self.assertIn("back where it was", run.output)
        self.assertEqual(self.tree(self.folder), before)
        self.assertEqual(self.names(self.folder), [BUNDLE])

    def test_previous_bundle_is_back_but_a_copy_that_cannot_be_removed_is_reported(self):
        """The second rename fails and the previous bundle is put back, but the copy left
        behind cannot be removed. The run must not claim the folder is exactly as it was:
        it says the copy is still there and where it is."""
        self.put("vendor")
        self.assertEqual(self.install().returncode, 0)
        before = self.tree(self.target)
        self.stand_in("mv", MV_REFUSES_SECOND_RENAME)
        self.stand_in("rm", RM_REFUSES_THE_COPY)
        run = self.restore()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("could not be moved into place", run.output)
        self.assertIn("previous bundle is", run.output)
        self.assertIn("back where it was", run.output)
        self.assertIn("could not be removed", run.output)
        new = self.folder / (BUNDLE + ".aalto2mod-new")
        self.assertIn(str(new), run.output)
        self.assertNotIn("folder is as it was", run.output)
        # The previous (modded) bundle is back and complete; the refused copy is still
        # under its temporary name, and the backup is untouched.
        self.assertEqual(self.tree(self.target), before)
        self.assertTrue(new.is_dir())
        self.assertFalse(self.old.exists())
        self.assertEqual(sha256(self.backup / EXECUTABLE), bundles.WHOLE_SHA256)

    def test_fresh_install_that_cannot_remove_its_copy_does_not_claim_a_previous_bundle(self):
        """There was no bundle in the folder before: a failed second rename and a failed
        removal of the copy must say so, and not claim a previous bundle was restored."""
        self.folder.mkdir()
        self.stand_in("mv", MV_REFUSES_SECOND_RENAME)
        self.stand_in("rm", RM_REFUSES_THE_COPY)
        run = self.install()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("could not be moved into place", run.output)
        self.assertIn("There was no previous bundle in the folder", run.output)
        self.assertNotIn("previous bundle is back", run.output)
        new = self.folder / (BUNDLE + ".aalto2mod-new")
        self.assertIn(str(new), run.output)
        self.assertTrue(new.is_dir())
        self.assertEqual(self.names(self.folder), [new.name])
        self.assertFalse(self.backup.exists())

    # ---- The temporary backup copy ---------------------------------------------------------

    def test_install_refused_over_a_leftover_backup_copy_leaves_it_in_place(self):
        """A refusal says that nothing was changed, and the exit must keep that true: the
        leftover is what the user is told to remove, so it must still be there."""
        self.put("vendor")
        leftover = self.put_backup_leftover()
        before = self.tree(self.backup_dir)
        run = self.install()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn(str(leftover), run.output)
        self.assertIn("Nothing was changed", run.output)
        self.assertEqual(self.tree(self.backup_dir), before,
                         "the refusal removed the leftover it told the user to remove")
        self.assertEqual(self.names(self.folder), [BUNDLE])

    def test_restore_refused_over_a_leftover_backup_copy_leaves_it_in_place(self):
        self.put("modded")
        shutil.copytree(bundles.pristine_bundle(), self.backup, symlinks=True)
        leftover = self.put_backup_leftover()
        before = self.tree(self.backup_dir), self.tree(self.folder)
        run = self.restore()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn(str(leftover), run.output)
        self.assertIn("Nothing was changed", run.output)
        self.assertEqual((self.tree(self.backup_dir), self.tree(self.folder)), before)

    def test_a_restore_with_nothing_to_do_leaves_a_leftover_backup_copy_in_place(self):
        """The restore script never makes the temporary backup copy. It removes none
        either, not on the exit that has nothing to do."""
        self.put("vendor")
        self.put_backup_leftover()
        before = self.tree(self.backup_dir)
        run = self.restore()
        self.assertEqual(run.returncode, 0, run.output)
        self.assertIn("already", run.output)
        self.assertEqual(self.tree(self.backup_dir), before,
                         "a restore that had nothing to do removed the leftover")

    def test_a_restore_that_does_its_work_leaves_a_leftover_backup_copy_in_place(self):
        """A leftover that is there when a restore starts makes the restore refuse over
        it (the test above). For a restore that does its work to meet one, it has to
        appear after that check: a stand-in for ditto puts it there while the copy for
        the exchange is made. The restore does its work, and leaves it where it is."""
        self.put("vendor")
        self.assertEqual(self.install().returncode, 0)
        self.assertFalse(self.backup_new.exists())
        self.stand_in("ditto", DITTO_AND_A_LEFTOVER_APPEARS)
        run = self.restore()
        self.assertEqual(run.returncode, 0, run.output)
        self.assertEqual(sha256(self.target / EXECUTABLE), bundles.WHOLE_SHA256)
        self.assertEqual(self.names(self.folder), [BUNDLE])
        self.assertTrue(self.backup_new.is_dir(),
                        "the restore removed what it did not put in the backup folder")

    def test_an_install_that_makes_the_backup_leaves_no_temporary_copy_behind(self):
        self.put("vendor")
        run = self.install()
        self.assertEqual(run.returncode, 0, run.output)
        self.assertEqual(self.names(self.backup_dir), [BACKUP])
        self.assertEqual(sha256(self.backup / EXECUTABLE), bundles.WHOLE_SHA256)

    def test_an_install_whose_backup_copy_fails_its_check_removes_the_temporary_copy(self):
        """The copy this run made is this run's to remove: it is incomplete, and nothing
        else is lost with it."""
        self.put("vendor")
        before = self.tree(self.folder)
        self.stand_in("ditto", DITTO_INCOMPLETE_INTO_BACKUP)
        run = self.install()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("did not pass its check", run.output)
        self.assertEqual(self.names(self.backup_dir), [], "the incomplete copy was left")
        self.assertEqual(self.tree(self.folder), before)
        self.assertEqual(self.names(self.folder), [BUNDLE])

    def test_an_install_whose_backup_cannot_be_moved_into_place_removes_the_temporary_copy(self):
        """Complete and checked, but not at the backup's place: it is still only this
        run's copy, and the vendor's bundle is still in the plugin folder."""
        self.put("vendor")
        before = self.tree(self.folder)
        self.stand_in("mv", MV_REFUSES_THE_BACKUP_MOVE)
        run = self.install()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("could not be moved into place", run.output)
        self.assertEqual(self.names(self.backup_dir), [], "the copy was left under the temporary name")
        self.assertEqual(self.tree(self.folder), before)

    def test_an_install_that_fails_after_the_backup_was_made_keeps_the_backup(self):
        """The copy has its place when the exchange begins. A failure there leaves it
        there, whole, and no temporary copy beside it."""
        self.put("vendor")
        before = self.tree(self.folder)
        self.stand_in("mv", MV_REFUSES_SECOND_RENAME)
        run = self.install()
        self.assertNotEqual(run.returncode, 0)
        self.assertIn("back where it was", run.output)
        self.assertEqual(self.names(self.backup_dir), [BACKUP])
        self.assertEqual(sha256(self.backup / EXECUTABLE), bundles.WHOLE_SHA256)
        self.assertEqual(self.tree(self.folder), before)

    # ---- The real plugin folder ----------------------------------------------

    def test_the_real_plugin_folder_is_asked_about(self):
        """Only the question is run here: the shared library of the two scripts is
        sourced in a scratch shell with a temporary folder, and asked as if that folder
        were the real one. Neither script is ever started with the default folder."""
        ask = '. tools/install_lib.sh && REAL_FOLDER=1 && confirm_real_folder "Replace it?"'
        env = {key: value for key, value in os.environ.items() if not key.startswith("AALTO2MOD_")}
        env["AALTO2MOD_INSTALL_DIR"] = str(self.folder)
        env["AALTO2MOD_BACKUP_DIR"] = str(self.backup_dir)

        def answer(text: str):
            return subprocess.run(["/bin/sh", "-c", ask], cwd=ROOT, env=env, input=text,
                                  capture_output=True, text=True, timeout=60)

        loud = answer("y\n")
        self.assertEqual(loud.returncode, 0, loud.stderr)
        self.assertIn("THE REAL PLUGIN FOLDER", loud.stdout)
        self.assertIn(str(self.folder), loud.stdout)
        self.assertEqual(answer("yes\n").returncode, 0)
        for no in ("n\n", "\n", ""):
            refused = answer(no)
            self.assertEqual(refused.returncode, 1, refused.stderr)
            self.assertIn("Not confirmed", refused.stderr)

        # Any other folder is not asked about, whatever the terminal would have said.
        quiet = subprocess.run(
            ["/bin/sh", "-c", '. tools/install_lib.sh && confirm_real_folder "Replace it?"'],
            cwd=ROOT, env=env, input="n\n", capture_output=True, text=True, timeout=60)
        self.assertEqual(quiet.returncode, 0, quiet.stderr)
        self.assertNotIn("Replace it?", quiet.stdout)


if __name__ == "__main__":
    unittest.main()
