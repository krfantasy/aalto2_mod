"""Renders the probe scenarios through the offline harness.

Each scenario is a 0.2 s render of note 69 at velocity 0.8 through the modded
bundle, with AALTO2MOD_PROBE_DIR pointing at build/probe/<scenario>, so the two
audio hooks dump the oscillator's input and output buffers there. The analysis
lives in analyze_probe.py; this script only renders.

Knob positions are always set with --norm: in this plugin plain == normalized for
every host parameter (they are 0..1), so plain units do not exist in the harness.

Standard library only.
"""

import shutil
import sys
from pathlib import Path

from tools.harness_cli import modded, render

ROOT = Path(__file__).resolve().parent.parent
PROBE_ROOT = ROOT / "build" / "probe"

SECONDS = "0.2"
NOTE = "69:0.8"

# One row per scenario: the flags on top of the shared --seconds/--note, and the
# probe environment beyond AALTO2MOD_PROBE_DIR.
SCENARIOS = {
    "base": [],
    "pitch": ["--note", "81:0.8"],
    "ratio": ["--norm", "osc/ratio=0.5"],
    "index": ["--norm", "osc/index=1"],
    "index_half": ["--norm", "osc/index=0.5"],
    "timbre": ["--norm", "osc/timbre=1"],
    "timbre_half": ["--norm", "osc/timbre=0.5"],
    "shape": ["--norm", "osc/waveshape=0.9"],
    "noise": ["--norm", "osc/noise=0.5"],
    "offset": ["--norm", "osc/offset=0.9"],
    "timbre_step": ["--norm", "osc/timbre=1@0.03"],
}

PROBE_CALLS = {"timbre_step": "1:60"}
PROBE_BUFFERS = {"timbre_step": "in1,in2,in3,in4,in5,in6"}


def render_scenario(name: str) -> Path:
    """One scenario: a fresh probe directory, one 0.2 s render, the dumps inside."""
    directory = PROBE_ROOT / name
    if directory.exists():
        shutil.rmtree(directory)  # fresh dumps: the index file is appended to
    directory.mkdir(parents=True)

    env = {"AALTO2MOD_PROBE_DIR": str(directory)}
    if name in PROBE_CALLS:
        env["AALTO2MOD_PROBE_CALLS"] = PROBE_CALLS[name]
    if name in PROBE_BUFFERS:
        env["AALTO2MOD_PROBE_BUFFERS"] = PROBE_BUFFERS[name]

    flags = ["--seconds", SECONDS, "--note", NOTE, *SCENARIOS[name]]
    wav = render(modded(), directory / "render.wav", *flags, env=env)
    print(f"{name}: rendered {wav}")
    return wav


def main() -> int:
    for name in SCENARIOS:
        render_scenario(name)
    return 0


if __name__ == "__main__":
    sys.exit(main())
