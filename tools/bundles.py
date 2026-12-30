"""The pristine and the patched Aalto 2 bundles under build/, the Mach-O facts behind
them, and what a bundle is. Run as a script it rebuilds the bundles and answers the
questions the install and restore scripts ask (see `main`)."""

import argparse
import hashlib
import json
import os
import shutil
import struct
import sys
from collections.abc import Iterator
from pathlib import Path

# Aalto 2 2.0.3, the one build the tooling accepts.
PRISTINE_BUNDLE = Path("/Library/Audio/Plug-Ins/VST3/Aalto 2.vst3")
WHOLE_SHA256 = "058cf759642f0285856a04ee587612a746a96cfa796fd70ab3e8d92c022ff500"
ARM64_SHA256 = "b8bfe203a2cc492b6bf79698cdcd203d688856b07dcd12179f804510314e9b04"

ROOT = Path(__file__).resolve().parent.parent
BUILD = ROOT / "build"
DYLIB_NAME = "libaalto2mod.dylib"
DYLIB = BUILD / DYLIB_NAME
EXECUTABLE = Path("Contents/MacOS/Aalto 2")
INFO_PLIST = Path("Contents/Info.plist")
PRISTINE_COPY = BUILD / "pristine" / PRISTINE_BUNDLE.name
# The modded bundle is built under its own name and reports its own plugin name and ID
# to the host, so it is told apart from the vendor's `Aalto 2.vst3` in the folder and in a
# DAW. The VST3 class id is derived from the CLAP plugin id, so both change together.
# The executable inside keeps the vendor's name (`EXECUTABLE`), which is what Info.plist's
# CFBundleExecutable still says.
MODDED_PLUGIN_NAME = "Aalto 2 Modded"
# The shipped CLAP plugin id is "Aalto 2-id" (10 bytes). The wrapper's plugin_create
# also compares against that in-place string, so the modded id keeps the same width and
# overwrites it in place; the VST3 class UID is derived from it.
MODDED_PLUGIN_ID = "Aalto2-Mod"
MODDED_BUNDLE_ID = "com.madronalabs.aalto2.modded"
MODDED_NAME = MODDED_PLUGIN_NAME + ".vst3"
MODDED_BUNDLE = BUILD / "modded" / MODDED_NAME
# What else decides what the patched bundle holds: the two modules that make it. A
# change to either rebuilds the bundle even when no dylib or bundle timestamp moved.
# A test can replace this tuple with temporary files to exercise that.
PATCHER_SOURCES = (
    Path(__file__).resolve(),
    (ROOT / "tools" / "patch_bundle.py").resolve(),
)
STAMP_NAME = ".aalto2mod-patch-stamp.json"
STAMP_FORMAT = 2
# The vendor's bundle as tools/install_mod.sh keeps it on its first run.
BACKUP = ROOT / "backup" / (PRISTINE_BUNDLE.name + ".orig")

FAT_MAGIC = 0xCAFEBABE
CPU_TYPES = {0x01000007: "x86_64", 0x0100000C: "arm64"}


def fat_slices(data: bytes) -> dict[str, tuple[int, int]]:
    """`{"x86_64": (offset, size), "arm64": (offset, size)}` from a universal file's fat
    header, which is big-endian."""
    magic, count = struct.unpack_from(">II", data)
    if magic != FAT_MAGIC:
        raise ValueError(f"not a universal Mach-O: magic {magic:#08x}")
    slices = {}
    for index in range(count):
        cputype, _, offset, size, _ = struct.unpack_from(">IIIII", data, 8 + 20 * index)
        slices[CPU_TYPES[cputype]] = (offset, size)
    return slices


def slice(data: bytes, arch: str) -> bytes:
    """The `arch` slice of a universal file. Raises when the fat header has no such slice."""
    offset, size = fat_slices(data)[arch]
    return data[offset:offset + size]


def header(mach_o: bytes) -> tuple[int, int]:
    """`(ncmds, sizeofcmds)` of a thin 64-bit Mach-O."""
    return struct.unpack_from("<II", mach_o, 16)


def load_commands(mach_o: bytes) -> Iterator[tuple[int, int]]:
    """Yields `(offset, cmd)` for each load command of a thin 64-bit Mach-O."""
    offset = 32
    for _ in range(header(mach_o)[0]):
        cmd, cmdsize = struct.unpack_from("<II", mach_o, offset)
        yield offset, cmd
        offset += cmdsize


def pristine_source() -> Path:
    """Where a missing `build/pristine` is copied from: `backup/Aalto 2.vst3.orig` once
    anything is at that path, before that the installed bundle.

    tools/install_mod.sh makes the backup on its first run. After it the installed bundle
    is the modded one, which the patcher refuses as a pristine source, so from then on
    the backup is the vendor's bundle the tooling copies from.
    """
    return BACKUP if os.path.lexists(BACKUP) else PRISTINE_BUNDLE


def pristine_bundle() -> Path:
    """`build/pristine/Aalto 2.vst3`: a copy of the vendor's bundle (`pristine_source()`),
    made once its build is verified. A no-op when the copy already exists."""
    from tools import patch_bundle  # imported here: patch_bundle imports this module

    if not PRISTINE_COPY.exists():
        source = pristine_source()
        patch_bundle.read_build(source)
        PRISTINE_COPY.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(source, PRISTINE_COPY, symlinks=True)
    return PRISTINE_COPY


def _digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _modded_inputs() -> dict[str, object]:
    """Everything that determines the bytes of a freshly patched bundle: the dylib, the
    vendor executable copied into it, and the patcher sources. The format version is
    part of the record, so changing the stamp or patch recipe invalidates old bundles."""
    inputs: dict[str, object] = {
        "format": STAMP_FORMAT,
        "dylib_sha256": _digest(DYLIB),
        "pristine_executable_sha256": _digest(pristine_bundle() / EXECUTABLE),
    }
    for index, path in enumerate(PATCHER_SOURCES):
        inputs[f"patcher_source_{index}_sha256"] = _digest(Path(path))
    return inputs


def _modded_outputs(bundle: Path) -> dict[str, str] | None:
    executable = bundle / EXECUTABLE
    dylib = bundle / EXECUTABLE.parent / DYLIB_NAME
    info_plist = bundle / INFO_PLIST
    if not executable.is_file() or not dylib.is_file() or not info_plist.is_file():
        return None
    return {
        "executable_sha256": _digest(executable),
        "dylib_sha256": _digest(dylib),
        "info_plist_sha256": _digest(info_plist),
    }


def _stamp_path(bundle: Path) -> Path:
    return bundle.parent / STAMP_NAME


def _write_stamp(bundle: Path) -> None:
    outputs = _modded_outputs(bundle)
    if outputs is None:
        raise RuntimeError(f"{bundle}: the patched bundle is missing its executable or dylib")
    stamp = {"format": STAMP_FORMAT, "inputs": _modded_inputs(), "outputs": outputs}
    _stamp_path(bundle).write_text(json.dumps(stamp, indent=2, sort_keys=True) + "\n")


def _modded_bundle_is_current(bundle: Path) -> bool:
    """Whether `bundle` was built from the current dylib, pristine executable and
    patcher sources, and its executable and dylib still have the bytes that build
    wrote. Any mismatch, a missing or malformed stamp included, asks for a rebuild."""
    try:
        stored = json.loads(_stamp_path(bundle).read_text())
        if not isinstance(stored, dict) or stored.get("format") != STAMP_FORMAT:
            return False
        return (
            stored.get("inputs") == _modded_inputs()
            and stored.get("outputs") == _modded_outputs(bundle)
        )
    except (OSError, ValueError, RecursionError):
        # A stamp that cannot be read, is not JSON, or nests too deeply to parse is
        # treated like one that does not match: rebuild from the known inputs.
        return False


def modded_bundle() -> Path:
    """`build/modded/Aalto 2 Modded.vst3`, rebuilt when missing, when its content stamp does
    not match the current inputs, or when the bundle no longer holds the bytes that
    stamp recorded. Dates are not consulted: touching a file changes nothing, and a
    changed patcher source or a restored old timestamp rebuilds the bundle."""
    if not DYLIB.is_file():
        raise FileNotFoundError(
            f"{DYLIB} is missing: build it with cmake --build build --target aalto2mod")
    if not _modded_bundle_is_current(MODDED_BUNDLE):
        _patch(MODDED_BUNDLE)
    return MODDED_BUNDLE


def pristine_executable() -> Path:
    """`Contents/MacOS/Aalto 2` of the pristine bundle."""
    return pristine_bundle() / EXECUTABLE


def modded_executable() -> Path:
    """`Contents/MacOS/Aalto 2` of the modded bundle (`build/modded/Aalto 2 Modded.vst3`)."""
    return modded_bundle() / EXECUTABLE


def _patch(out: Path) -> None:
    """Build the modded bundle at `out` from the pristine bundle and the dylib, then
    record the content stamp its freshness is judged by."""
    from tools import patch_bundle  # imported here: patch_bundle imports this module

    patch_bundle.patch_bundle(pristine_bundle(), DYLIB, out)
    _write_stamp(out)


def main(argv=None) -> None:
    """What `python3 tools/bundles.py` does:

    - no command: rebuild both bundles and print their paths;
    - `modded`: bring `build/modded` up to date with its inputs and print its path;
    - `classify BUNDLE...`: print what each bundle is, one line per bundle, as
      `patch_bundle.classify` names it: vendor, modded, unknown or missing.

    The install and restore scripts (tools/install_mod.sh, tools/restore_original.sh)
    work through the last two. When a bundle that is needed is not the vendor's build, or
    cannot be read, the command ends with one line, not a traceback.
    """
    parser = argparse.ArgumentParser(
        description="The pristine and the modded Aalto 2 bundle under build/.")
    commands = parser.add_subparsers(dest="command")
    commands.add_parser(
        "modded", help="bring build/modded up to date with its inputs and print its path")
    classify = commands.add_parser(
        "classify", help="print what each BUNDLE is: vendor, modded, unknown or missing")
    classify.add_argument("bundle", type=Path, nargs="+")
    args = parser.parse_args(argv)

    from tools import patch_bundle  # imported here: patch_bundle imports this module
    try:
        if args.command == "modded":
            print(modded_bundle())
        elif args.command == "classify":
            for bundle in args.bundle:
                print(patch_bundle.classify(bundle))
        else:
            pristine_bundle()
            _patch(MODDED_BUNDLE)
            print(PRISTINE_COPY)
            print(MODDED_BUNDLE)
    except (patch_bundle.BuildMismatch, patch_bundle.PristineOutput, OSError) as failure:
        sys.exit(f"tools/bundles.py: {failure}")


if __name__ == "__main__":
    # Run as a script, the repository root is not on sys.path. Put it there so `tools` imports.
    sys.path.insert(0, str(ROOT))
    main()
