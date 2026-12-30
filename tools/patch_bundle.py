"""Patch a copy of the Aalto 2 bundle so that its arm64 slice loads libaalto2mod.dylib
and reports itself as `Aalto 2 Modded` with its own plugin id, and name what a bundle is:
the vendor's build, a modded one, anything else."""

import hashlib
import os
import plistlib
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
# The plugin identity in the shipped arm64 slice: one `clap_plugin_descriptor` in
# __DATA_CONST.__const points at one "Aalto 2" C string for the name and one
# "Aalto 2-id" C string for the id in __TEXT.__cstring. The VST3 wrapper derives its
# class UID from the CLAP id, so both strings have to change for a separately listed
# plugin in a host.
VENDOR_PLUGIN_NAME = "Aalto 2"
VENDOR_PLUGIN_ID = "Aalto 2-id"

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


def _place_descriptor_string(patched: bytearray, arm64: bytes, old_text: str,
                             new_text: str, start: int) -> int:
    """Point the descriptor's pointer to `old_text` at a copy of `new_text` in the header
    padding from `start` on; return where the next string may start.

    `patched` is `arm64` already modified by an earlier call; the old string and its
    unique pointer are looked up in the original `arm64`. The vendor's old string stays
    in place, unreferenced.
    """
    encoded = new_text.encode()
    if not encoded or b"\0" in encoded:
        raise ValueError(f"invalid plugin string {new_text!r}")
    old = old_text.encode() + b"\0"
    if arm64.count(old) != 1:
        raise BuildMismatch(f"expected one {old!r} string in the arm64 slice, "
                            f"found {arm64.count(old)}")
    old_offset = arm64.index(old)
    pointer = struct.pack("<Q", old_offset)
    if arm64.count(pointer) != 1:
        raise BuildMismatch(f"expected one pointer to {old!r} in the arm64 slice, "
                            f"found {arm64.count(pointer)}")
    pointer_offset = arm64.index(pointer)
    start = (start + 7) & ~7
    needed = len(encoded) + 1
    if start + needed > FIRST_SECTION:
        raise BuildMismatch(f"{new_text!r} does not fit in the header padding: no room "
                            f"before {FIRST_SECTION:#x}")
    if any(arm64[start:start + needed]):
        raise BuildMismatch(f"the header padding at {start:#x} is not empty")
    patched[start:start + needed] = encoded + b"\0"
    struct.pack_into("<Q", patched, pointer_offset, start)
    return start + needed


def set_plugin_identity(arm64: bytes, name: str, plugin_id: str) -> bytes:
    """`arm64` reporting plugin `name` and CLAP plugin id `plugin_id`; the same length.

    The shipped slice has the `clap_plugin_descriptor`'s name and id fields pointing at
    the C strings `Aalto 2` and `Aalto 2-id`. The new name is longer and does not fit in
    place, so it is written into the empty padding between the load commands and the
    first section and the descriptor's name pointer is changed to point at it.

    The new id is the same width as the vendor's and overwrites it in place: besides the
    descriptor, the CLAP wrapper's plugin_create compares the requested id against that
    in-place string, so both have to see the same new value. The VST3 wrapper derives
    its class UID from the CLAP id, so the new id also gives the modded build its own
    VST3 class id, which a host lists separately from the vendor's plugin.

    Raises `BuildMismatch` when the slice is not the shipped layout (one copy and one
    pointer of the name, one id string), or when the new name does not fit in the header
    padding. Raises `ValueError` when the new id is not the vendor id's width.
    """
    old_id_text = VENDOR_PLUGIN_ID.encode()
    new_id_text = plugin_id.encode()
    if len(new_id_text) != len(old_id_text) or b"\0" in new_id_text:
        raise ValueError(f"plugin id {plugin_id!r} must be {len(old_id_text)} bytes, "
                         f"the width of the vendor id {VENDOR_PLUGIN_ID!r}")
    old_id = old_id_text + b"\0"
    if arm64.count(old_id) != 1:
        raise BuildMismatch(f"expected one {old_id!r} string in the arm64 slice, "
                            f"found {arm64.count(old_id)}")
    id_offset = arm64.index(old_id)
    patched = bytearray(arm64)
    ncmds, sizeofcmds = bundles.header(arm64)
    start = (32 + sizeofcmds + 15) & ~15
    _place_descriptor_string(patched, arm64, VENDOR_PLUGIN_NAME, name, start)
    patched[id_offset:id_offset + len(old_id)] = new_id_text + b"\0"
    return bytes(patched)


def set_info_plist_identity(path: Path, name: str, bundle_id: str) -> None:
    """Set `CFBundleName` and `CFBundleIdentifier` in the bundle's Info.plist.

    `CFBundleExecutable` stays the vendor executable's name and the version stays the
    vendor's; the name and bundle id tell this bundle apart from the vendor's.
    """
    with path.open("rb") as stream:
        info = plistlib.load(stream)
    if not isinstance(info, dict):
        raise BuildMismatch(f"{path}: Info.plist is not a dictionary")
    info["CFBundleName"] = name
    info["CFBundleIdentifier"] = bundle_id
    with path.open("wb") as stream:
        plistlib.dump(info, stream)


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
    """Copy bundle `src` to `out`, patched so that its arm64 slice loads `dylib` and
    reports itself as `Aalto 2 Modded`, and re-sign both.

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
    arm64 = add_load_dylib(data[offset:offset + size], LOAD_PATH)
    data[offset:offset + size] = set_plugin_identity(
        arm64, bundles.MODDED_PLUGIN_NAME, bundles.MODDED_PLUGIN_ID)

    out.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=out.parent) as staging:
        staged = Path(staging) / out.name
        macos = staged / bundles.EXECUTABLE.parent
        shutil.copytree(src, staged, symlinks=True)
        (staged / bundles.EXECUTABLE).write_bytes(data)
        shutil.copy2(dylib, macos / bundles.DYLIB_NAME)
        set_info_plist_identity(staged / bundles.INFO_PLIST, bundles.MODDED_PLUGIN_NAME,
                                bundles.MODDED_BUNDLE_ID)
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
