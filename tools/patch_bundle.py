"""Patch a copy of the Aalto 2 bundle so that its arm64 slice loads libaalto2mod.dylib,
and name what a bundle is: the vendor's build, a modded one, anything else."""

import hashlib
import os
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

# What `classify` names a bundle.
VENDOR = "vendor"
MODDED = "modded"
UNKNOWN = "unknown"
MISSING = "missing"


class BuildMismatch(Exception):
    """The executable is not the Aalto 2 build the patcher was written for."""


class PristineOutput(Exception):
    """`out` names the vendor's bundle, which the patcher never writes to."""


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


def loads_mod(arm64: bytes) -> bool:
    """Whether the thin arm64 slice `arm64` has an `LC_LOAD_DYLIB` of the mod's dylib: the
    one command `add_load_dylib` appends, and what makes a bundle a modded one.

    Read with bounds of its own, not through `bundles.load_commands`: the slice can be
    any bytes, and a command list that does not end must not keep this reading.
    """
    ncmds, sizeofcmds = bundles.header(arm64)
    offset, end = 32, 32 + sizeofcmds
    if end > len(arm64):
        return False
    for _ in range(ncmds):
        if offset + 8 > end:
            return False
        cmd, cmdsize = struct.unpack_from("<II", arm64, offset)
        if cmdsize < 8 or offset + cmdsize > end:
            return False
        if cmd == LC_LOAD_DYLIB:
            name_offset = struct.unpack_from("<I", arm64, offset + 8)[0]
            name = arm64[offset + name_offset:offset + cmdsize].split(b"\0", 1)[0]
            if name == LOAD_PATH.encode():
                return True
        offset += cmdsize
    return False


def classify(bundle: Path) -> str:
    """What is at `bundle`, read from its main executable: `VENDOR` when it is Aalto 2
    2.0.3 as shipped, by the SHA-256 of the whole binary; `MODDED` when its arm64 slice
    loads the mod's dylib; `MISSING` when nothing is at the path; `UNKNOWN` for anything
    else that is there, a folder without the executable included.

    tools/install_mod.sh and tools/restore_original.sh replace a bundle only after
    naming it `VENDOR` or `MODDED`, so nothing else is ever removed by them.
    """
    if not os.path.lexists(bundle):
        return MISSING
    executable = bundle / bundles.EXECUTABLE
    if not executable.is_file():
        return UNKNOWN
    data = executable.read_bytes()
    if hashlib.sha256(data).hexdigest() == bundles.WHOLE_SHA256:
        return VENDOR
    try:
        # Not a universal file, one without an arm64 slice, or a malformed one: unknown.
        return MODDED if loads_mod(bundles.slice(data, "arm64")) else UNKNOWN
    except (ValueError, KeyError, struct.error):
        return UNKNOWN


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


def refuse_pristine(src: Path, out: Path) -> None:
    """Raises `PristineOutput` when `out` names the vendor's bundle: when it resolves to
    the path of `src`, or when a bundle whose binary is the vendor's build lies there.

    `patch_bundle` removes whatever is at `out` before it moves its own bundle there, so
    this is asked before anything is written. The vendor's bundle is never modified, and
    the copies of it in this repository (`build/pristine`, `backup`) are told by their
    binary, not by their path.
    """
    if os.path.lexists(out) and (out.resolve() == src.resolve() or classify(out) == VENDOR):
        raise PristineOutput(f"{out} is the vendor's bundle, which is never overwritten")


def patch_bundle(src: Path, dylib: Path, out: Path) -> None:
    """Copy bundle `src` to `out`, patched so that its arm64 slice loads `dylib`, and
    re-sign both.

    Nothing is written unless `out` is nowhere near the vendor's bundle: it is refused,
    with `PristineOutput`, when it is the path of `src` or when what lies at it is a
    bundle whose binary is the vendor's build (see `refuse_pristine`). The build of `src`
    is verified next, so nothing is written for an unknown build either. The bundle is
    built beside `out` and moved into place, so `out` is complete or absent.
    """
    refuse_pristine(src, out)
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
