"""The pristine and the patched Aalto 2 bundles under build/, the Mach-O facts behind
them, and what a bundle is. Run as a script it rebuilds the bundles and answers the
questions the install and restore scripts ask (see `main`)."""

import argparse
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
PRISTINE_COPY = BUILD / "pristine" / PRISTINE_BUNDLE.name
MODDED_BUNDLE = BUILD / "modded" / PRISTINE_BUNDLE.name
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


def modded_bundle() -> Path:
    """`build/modded/Aalto 2.vst3`, rebuilt when missing or older than
    `build/libaalto2mod.dylib`."""
    if not DYLIB.is_file():
        raise FileNotFoundError(
            f"{DYLIB} is missing: build it with cmake --build build --target aalto2mod")
    executable = MODDED_BUNDLE / EXECUTABLE
    # The bundle directory keeps the vendor's mtime after the copy, so age the executable,
    # the file codesign writes last.
    if not executable.exists() or executable.stat().st_mtime_ns < DYLIB.stat().st_mtime_ns:
        _patch(MODDED_BUNDLE)
    return MODDED_BUNDLE


def pristine_executable() -> Path:
    """`Contents/MacOS/Aalto 2` of the pristine bundle."""
    return pristine_bundle() / EXECUTABLE


def modded_executable() -> Path:
    """`Contents/MacOS/Aalto 2` of the modded bundle."""
    return modded_bundle() / EXECUTABLE


def _patch(out: Path) -> None:
    """Build the modded bundle at `out` from the pristine bundle and the dylib."""
    from tools import patch_bundle  # imported here: patch_bundle imports this module

    patch_bundle.patch_bundle(pristine_bundle(), DYLIB, out)


def main(argv=None) -> None:
    """What `python3 tools/bundles.py` does:

    - no command: rebuild both bundles and print their paths;
    - `modded`: bring `build/modded` up to date with the dylib and print its path;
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
        "modded", help="bring build/modded up to date with the dylib and print its path")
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
