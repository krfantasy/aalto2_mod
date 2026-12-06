"""The pristine and the patched Aalto 2 bundles under build/, and the Mach-O facts behind them."""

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


def pristine_bundle() -> Path:
    """`build/pristine/Aalto 2.vst3`: a copy of the installed plugin, made once its build
    is verified. A no-op when the copy already exists."""
    from tools import patch_bundle  # imported here: patch_bundle imports this module

    if not PRISTINE_COPY.exists():
        patch_bundle.read_build(PRISTINE_BUNDLE)
        PRISTINE_COPY.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(PRISTINE_BUNDLE, PRISTINE_COPY, symlinks=True)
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


def main() -> None:
    """Rebuild both bundles: copy the pristine one when missing, patch the modded one again."""
    pristine_bundle()
    _patch(MODDED_BUNDLE)
    print(PRISTINE_COPY)
    print(MODDED_BUNDLE)


if __name__ == "__main__":
    # Run as a script, the repository root is not on sys.path. Put it there so `tools` imports.
    sys.path.insert(0, str(ROOT))
    main()
