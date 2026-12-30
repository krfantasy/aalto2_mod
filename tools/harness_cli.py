"""Run the offline VST3 harness binary and decode its machine-readable output.

The harness (build/harness/aalto2_harness) loads a bundle, lists its parameters,
renders a note to a WAV file and analyses the result. This module is the way the
Python tests call it: every function fails the test unless the harness exits 0.
"""

import json
import os
import struct
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# The harness binary; AALTO2_HARNESS overrides it.
HARNESS = os.environ.get("AALTO2_HARNESS") or str(ROOT / "build" / "harness" / "aalto2_harness")

# Title substrings of the parameters later tasks address, by short name. Confirmed
# against the plugin in Task 4 (see docs/research/aalto-2.0.3-arm64.md).
TITLE = {"pitch": "osc/pitch", "ratio": "osc/ratio", "index": "osc/index", "timbre": "osc/timbre",
         "fm": "osc/fm", "am": "osc/am", "timbre_mod": "osc/timbre_mod",
         "waveshape": "osc/waveshape", "noise": "osc/noise", "offset": "osc/offset"}


class HarnessError(RuntimeError):
    """The harness exited non-zero or could not be run."""


def pristine() -> Path:
    """`build/pristine/Aalto 2.vst3`, copied from the installed plugin on first use."""
    from tools import bundles
    return bundles.pristine_bundle()


def modded() -> Path:
    """`build/modded/Aalto 2 Modded.vst3`, rebuilt whenever its content stamp no longer
    matches the current dylib, vendor executable, patcher sources or the bundle's recorded
    output bytes; file timestamps are not consulted."""
    from tools import bundles
    return bundles.modded_bundle()


def run(*args, env=None) -> str:
    """Runs the harness with `args`, returns its stdout. Raises HarnessError with the
    harness's stderr when the exit code is non-zero. `env` is merged over a copy of
    os.environ, so the child always gets a full environment."""
    full_env = dict(os.environ)
    if env:
        full_env.update(env)
    try:
        proc = subprocess.run([HARNESS, *args], capture_output=True, text=True, env=full_env)
    except FileNotFoundError as err:
        raise HarnessError(f"harness binary missing: {HARNESS} (build it with "
                           f"cmake --build build --target aalto2_harness)") from err
    if proc.returncode != 0:
        raise HarnessError(f"aalto2_harness {' '.join(args)} exited {proc.returncode}: "
                           f"{proc.stderr.strip()}")
    return proc.stdout


def params(bundle, *flags) -> list[dict]:
    """One dict per parameter: id (int), title (str), normalized, plain (floats)."""
    rows = []
    for line in run("params", str(bundle), *flags).splitlines():
        fields = line.split("\t")
        if len(fields) != 4:
            raise HarnessError(f"unexpected params line: {line!r}")
        rows.append({"id": int(fields[0]), "title": fields[1],
                     "normalized": float(fields[2]), "plain": float(fields[3])})
    return rows


def render(bundle, out, *flags, env=None) -> Path:
    """Renders the default note (69 at velocity 0.8 for 2.0 s) plus `flags` to `out`."""
    run("render", str(bundle), "--out", str(out), *flags, env=env)
    return Path(out)


def compare(a, b) -> dict:
    """`max_abs_diff`, `num_diff` and `nonfinite_diff` between two WAV files.

    `max_abs_diff` is the largest absolute difference over differing sample pairs where
    both values are finite; `num_diff` counts every sample that is not bitwise identical
    (including -0.0 vs 0.0 and non-finite values); `nonfinite_diff` counts the differing
    samples where at least one side is NaN or infinite. Non-finite pairs never contribute
    to `max_abs_diff`."""
    return json.loads(run("compare", str(a), str(b)))


def stats(wav) -> dict:
    """`frames`, `peak`, `rms`, `first_nonzero`, `nonfinite` of a WAV file."""
    return json.loads(run("stats", str(wav)))


def tone(wav, freq) -> dict:
    """Goertzel amplitude of `freq` over the whole file (`amplitude`)."""
    return json.loads(run("tone", str(wav), "--freq", str(freq)))


# ---- The patcher -------------------------------------------------------------------------------
#
# The patcher is one property of the plugin's state, `patcher_matrix`. Its record in the
# bytes a saved state holds is: the byte 'P', the name's length in three bytes, the name,
# then a word with the value's type in its low nibble and its size in bytes above it, then
# the value (ml::readValueFromBinary, 0x278158). The value is 512 bytes, of which
# AaltoSynth::processBlock copies the first 128 into the synthesizer (0x1e4f0-0x1e598)
# and processVoice tests bit by bit: 16 rows of 64 bits, one row per patcher source and
# one bit per inlet (the loop at 0x234e8). A cord is one bit, bit number = source * 64 +
# inlet, little-endian within its byte.
#
# Measured in the offline harness on 2026-12-11 and 2026-12-12: source 15 is envelope
# 2's output, and inlet 25 is the mod index, the cord into it scaled by `osc/index_p`,
# the amount `kPatcherAmountParams` names for that inlet. The index row is the knob plus
# (2a - 1) * 40 times the envelope's level, a the amount's norm, held between 0 and 20:
# with the knob at zero and the envelope at its full level it reads 20.0 at `osc/index_p`
# 1 and 0.75, 8.0 at 0.6, and 0 at 0.5, the default, and below.
_PATCHER_MATRIX = b"P\x0e\x00\x00patcher_matrix"


def state_with_cords(path, *cords) -> Path:
    """The plugin's default state with `cords` added to its patcher, at `path`.

    A cord is a `(source, inlet)` pair of patcher numbers. The default state is the one
    the pristine plugin saves, so nothing else in it is the mod's.
    """
    path = Path(path)
    render(pristine(), path.with_suffix(".wav"), "--seconds", "0.1", "--save-state", str(path))
    data = bytearray(path.read_bytes())
    if data.count(_PATCHER_MATRIX) != 1:
        raise HarnessError(f"{path}: no single patcher_matrix record in the saved state")
    record = data.find(_PATCHER_MATRIX)
    word = struct.unpack_from("<I", data, record + len(_PATCHER_MATRIX))[0]
    size, kind = word >> 4, word & 0xF
    if kind != 3 or size < 128:
        raise HarnessError(f"{path}: patcher_matrix is not the 512-byte matrix (type {kind}, {size} bytes)")
    matrix = record + len(_PATCHER_MATRIX) + 4
    for source, inlet in cords:
        bit = source * 64 + inlet
        data[matrix + (bit >> 3)] |= 1 << (bit & 7)
    path.write_bytes(data)
    return path
