"""Integration tests for the DSP routes of the mod, starting with the FM gate.

With osc/fm off, the voice hook zeroes row 3 of the oscillator's input rows just
before the plugin calls the oscillator. The mod index knob reaches the oscillator only
through that row, so with the gate closed the modulation oscillator no longer reaches
the carrier's pitch: the full index knob then sounds exactly like an index of zero.
With osc/fm on, the default, the hook writes nothing.

Knob positions are always set with --norm: in this plugin plain == normalized for
every host parameter (0..1), so `--norm osc/index=1` is the full knob.

Scratch files (the WAVs and the mod's log) go into a per-test temporary directory;
nothing inside the repository is written except under build/.
"""

import tempfile
import unittest
from pathlib import Path

from tools import harness_cli as h

# Long enough for the pitch modulation of a full index knob to show.
SECONDS = "1.0"

# The tolerance of the FM-off comparison. The gate gives the oscillator the index row
# an index of zero gives, so the two renders should agree sample for sample (measured:
# exactly 0); the tolerance only leaves room for float-level drift.
FM_OFF_TOLERANCE = 1e-5
# What the index knob has to be worth for the FM-off comparison to prove anything.
KNOB_AUDIBLE = 1e-3


class FmGateTests(unittest.TestCase):
    def setUp(self) -> None:
        self._scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self._scratch.cleanup)

    def tmp(self, name: str) -> Path:
        """`name` inside this test's own temporary directory: a path that does not exist yet."""
        return Path(self._scratch.name) / name

    def render_modded(self, name: str, *flags: str) -> Path:
        """A render of the modded bundle with the mod's log on.

        The log proves the gate was live: the gate is the voice hook's work, and a
        hook that did not install ("skip voice": a word mismatch or a protection
        failure) renders bit-identical too, so the sound alone could not tell.
        """
        log = self.tmp(f"{Path(name).stem}.log")
        wav = h.render(h.modded(), self.tmp(name), "--seconds", SECONDS, *flags,
                       env={"AALTO2MOD_LOG": str(log)})
        self.assertIn("installed voice", log.read_text().splitlines())
        return wav

    def test_fm_on_is_bit_identical_to_pristine(self):
        # FM on is the default, so the hook writes nothing: the modded render equals
        # the pristine one, at the full index knob, where there is something to gate.
        pristine = h.render(h.pristine(), self.tmp("pristine.wav"), "--seconds", SECONDS,
                            "--norm", "osc/index=1")
        modded = self.render_modded("modded.wav", "--norm", "osc/index=1")
        result = h.compare(pristine, modded)
        self.assertEqual(result["max_abs_diff"], 0)
        self.assertEqual(result["num_diff"], 0)

    def test_fm_off_with_index_full_matches_pristine_index_zero(self):
        # The gate: the modded plugin at the full index knob with FM off ...
        gated = self.render_modded("modded-fm-off.wav", "--norm", "osc/index=1",
                                   "--norm", "osc/fm=0")
        # ... sounds like the pristine plugin with the index knob at zero.
        index_zero = h.render(h.pristine(), self.tmp("pristine-index-zero.wav"),
                              "--seconds", SECONDS, "--norm", "osc/index=0")
        result = h.compare(gated, index_zero)
        self.assertLess(result["max_abs_diff"], FM_OFF_TOLERANCE)

        # The comparison is not vacuous: the index knob demonstrably changes the
        # pristine sound, so matching the index-zero render means the gate did
        # something. Without the gate this render is the pristine index-full one.
        index_full = h.render(h.pristine(), self.tmp("pristine-index-full.wav"),
                              "--seconds", SECONDS, "--norm", "osc/index=1")
        knob = h.compare(index_zero, index_full)
        self.assertGreater(knob["max_abs_diff"], KNOB_AUDIBLE)


if __name__ == "__main__":
    unittest.main()
