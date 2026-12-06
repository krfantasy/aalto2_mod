"""Run the offline VST3 harness binary and decode its machine-readable output.

The harness (build/harness/aalto2_harness) loads a bundle, lists its parameters,
renders a note to a WAV file and analyses the result. This module is the way the
Python tests call it: every function fails the test unless the harness exits 0.
"""

import json
import os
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
    """`build/modded/Aalto 2.vst3`, patched again whenever the dylib is newer."""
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
    """`max_abs_diff` and `num_diff` between two WAV files."""
    return json.loads(run("compare", str(a), str(b)))


def stats(wav) -> dict:
    """`frames`, `peak`, `rms`, `first_nonzero`, `nonfinite` of a WAV file."""
    return json.loads(run("stats", str(wav)))


def tone(wav, freq) -> dict:
    """Goertzel amplitude of `freq` over the whole file (`amplitude`)."""
    return json.loads(run("tone", str(wav), "--freq", str(freq)))
