"""Patch a copy of the Aalto 2 bundle so that its arm64 slice loads libaalto2mod.dylib."""

import hashlib
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

from tools import bundles

LC_LOAD_DYLIB = 0xC
COMMAND_SIZE = 64
NAME_OFFSET = 24
# __text, the first section of the arm64 slice. Load commands must end before it.
FIRST_SECTION = 0x5F78
LOAD_PATH = "@loader_path/" + bundles.DYLIB_NAME


class BuildMismatch(Exception):
    """The executable is not the Aalto 2 build the patcher was written for."""


def read_build(bundle: Path) -> bytes:
    """The bytes of the main executable in `bundle`, when it is Aalto 2 2.0.3.

    Raises `BuildMismatch` for anything else.
    """
    executable = bundle / bundles.EXECUTABLE
    data = executable.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    if digest != bundles.WHOLE_SHA256:
        raise BuildMismatch(f"{executable}: sha256 {digest}, expected {bundles.WHOLE_SHA256}")
    return data


def add_load_dylib(arm64: bytes, name: str) -> bytes:
    """`arm64` with one `LC_LOAD_DYLIB` of `name` appended to its load commands; the same length.

    Raises `BuildMismatch` when the 64-byte command does not fit between the load commands
    and the first section.
    """
    ncmds, sizeofcmds = bundles.header(arm64)
    end = 32 + sizeofcmds
    if end + COMMAND_SIZE > FIRST_SECTION:
        raise BuildMismatch(f"load commands end at {end:#x}: no room before {FIRST_SECTION:#x}")
    path = name.encode()
    if len(path) >= COMMAND_SIZE - NAME_OFFSET:
        raise ValueError(f"{name!r} does not fit the {COMMAND_SIZE - NAME_OFFSET}-byte name field")
    command = struct.pack("<IIIIII", LC_LOAD_DYLIB, COMMAND_SIZE, NAME_OFFSET, 0, 0x1000, 0x1000)
    command += path.ljust(COMMAND_SIZE - NAME_OFFSET, b"\0")
    patched = bytearray(arm64)
    patched[end:end + COMMAND_SIZE] = command
    struct.pack_into("<II", patched, 16, ncmds + 1, sizeofcmds + COMMAND_SIZE)
    return bytes(patched)


def patch_bundle(src: Path, dylib: Path, out: Path) -> None:
    """Copy bundle `src` to `out`, patched so that its arm64 slice loads `dylib`, and
    re-sign both.

    The build of `src` is verified first, so nothing is written for an unknown build. The
    bundle is built beside `out` and moved into place, so `out` is complete or absent.
    """
    data = bytearray(read_build(src))
    if not dylib.is_file():
        raise FileNotFoundError(f"{dylib} does not exist")
    offset, size = bundles.fat_slices(data)["arm64"]
    data[offset:offset + size] = add_load_dylib(data[offset:offset + size], LOAD_PATH)

    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as staging:
        staged = Path(staging) / out.name
        macos = staged / bundles.EXECUTABLE.parent
        shutil.copytree(src, staged, symlinks=True)
        (staged / bundles.EXECUTABLE).write_bytes(data)
        shutil.copy2(dylib, macos / bundles.DYLIB_NAME)
        _sign(macos / bundles.DYLIB_NAME)     # first: the bundle's signature seals the dylib's
        _sign(staged)
        if out.exists():
            shutil.rmtree(out)
        staged.rename(out)


def _sign(path: Path) -> None:
    """Re-sign `path` ad hoc. Raises when codesign fails."""
    result = subprocess.run(["codesign", "-f", "-s", "-", "--timestamp=none", str(path)],
                            capture_output=True, text=True)
    if result.returncode != 0:
        raise RuntimeError(
            f"codesign failed on {path} (exit {result.returncode}):\n{result.stderr.strip()}")
