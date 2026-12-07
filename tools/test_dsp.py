"""Integration tests for the DSP routes of the mod: the FM gate, the AM route and the
timbre route.

With osc/fm off, the voice hook zeroes row 3 of the oscillator's input rows just
before the plugin calls the oscillator. The mod index knob reaches the oscillator only
through that row, so with the gate closed the modulation oscillator no longer reaches
the carrier's pitch: the full index knob then sounds exactly like an index of zero.
With osc/fm on, the default, the hook writes nothing.

With osc/am on, the after-core hook crossfades the carrier the oscillator core has
just written toward the carrier times the modulator, `carrier * ((1 - r) + r * mod)`,
with r ramped over about 8 ms and the mod index knob as the depth (index 0 is dry,
the full knob is a pure ring modulation). With osc/am off, the default, the hook
writes nothing, and with the knob at zero it has nothing to modulate: both renders
are bit-identical to the pristine plugin.

With osc/timbre_mod on, the core-timbre hook adds the modulator to the carrier's fold
amount, `clamp(timbre + 0.5 * r * mod, 0, 1)`, around the position of the timbre knob
and with the mod index knob as the depth (at the full knob the fold amount swings half
the knob's range to either side), r ramped like the AM crossfade. With osc/timbre_mod
off, the default, the hook writes nothing, and with the mod index knob at zero it has
nothing to modulate: both renders are bit-identical to the pristine plugin.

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

# The note the AM tests ring-modulate: the one the plugin sounds at 220 Hz (A3) in its
# default state, at velocity 0.8. The checks below measure at the carrier's own
# frequency. Measured on the pristine plugin (rising zero crossings per second, and
# `tone`): note 69 sounds 220 Hz, note 57 110 Hz, note 81 440 Hz — the default patch
# is an octave below concert pitch (osc/pitch defaults to 3/7 of its range).
NOTE_A3 = "69:0.8"
CARRIER_HZ = 220
# What the dry carrier has to be worth for the ring-modulation comparison to prove
# anything, and how much of it may survive the ring modulation.
CARRIER_AUDIBLE = 0.01
RING_RESIDUAL = 0.1


class RenderTestCase(unittest.TestCase):
    """A test with its own temporary directory and the modded render with the log on."""

    def setUp(self) -> None:
        self._scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self._scratch.cleanup)

    def tmp(self, name: str) -> Path:
        """`name` inside this test's own temporary directory: a path that does not exist yet."""
        return Path(self._scratch.name) / name

    def render_modded(self, name: str, *flags: str, hooks=("voice",)) -> Path:
        """A render of the modded bundle with the mod's log on.

        The log proves the hooks were live: the gate is the voice hook's work, the
        AM route is the after-core hook's and the timbre route the core-timbre hook's,
        and a hook that did not install ("skip voice", "skip after-core", "skip
        timbre": a word mismatch or a protection failure) renders bit-identical too,
        so the sound alone could not tell.
        """
        log = self.tmp(f"{Path(name).stem}.log")
        wav = h.render(h.modded(), self.tmp(name), "--seconds", SECONDS, *flags,
                       env={"AALTO2MOD_LOG": str(log)})
        installed = log.read_text().splitlines()
        for hook in hooks:
            self.assertIn(f"installed {hook}", installed)
        return wav


class FmGateTests(RenderTestCase):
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


class AmRouteTests(RenderTestCase):
    def render_am(self, name: str, *flags: str) -> Path:
        """A modded render of A3 with the voice and the after-core hook proven live."""
        return self.render_modded(name, "--note", NOTE_A3, *flags,
                                  hooks=("voice", "after-core"))

    def test_am_on_with_index_zero_is_bit_identical_to_pristine(self):
        # AM on, with the mod index knob at its default of zero: the route has no
        # depth, so it leaves every carrier sample as the core wrote it and the render
        # equals the pristine default one. That the toggle does something once there
        # is a depth is the next test's to show.
        pristine = h.render(h.pristine(), self.tmp("pristine.wav"), "--seconds", SECONDS,
                            "--note", NOTE_A3)
        modded = self.render_am("modded.wav", "--norm", "osc/am=1")
        result = h.compare(pristine, modded)
        self.assertEqual(result["max_abs_diff"], 0)
        self.assertEqual(result["num_diff"], 0)

    def test_am_ring_modulates_at_full_depth(self):
        # FM off on both, so the index knob feeds the AM route alone. a: the carrier
        # dry (AM off); b: ring-modulated at the full knob (AM on).
        a = self.render_am("modded-am-off.wav", "--norm", "osc/fm=0", "--norm", "osc/index=1")
        b = self.render_am("modded-am-on.wav", "--norm", "osc/fm=0", "--norm", "osc/index=1",
                           "--norm", "osc/am=1")

        # The dry carrier sounds its note ...
        amplitude_a = h.tone(a, CARRIER_HZ)["amplitude"]
        self.assertGreater(amplitude_a, CARRIER_AUDIBLE)
        # ... and the ring modulation takes the note's frequency away: the modulator
        # runs at the carrier's own frequency by default, so their product has none
        # of the carrier's fundamental left ...
        amplitude_b = h.tone(b, CARRIER_HZ)["amplitude"]
        self.assertLess(amplitude_b, RING_RESIDUAL * amplitude_a)
        # ... but it is still a sound, not silence.
        stats_b = h.stats(b)
        self.assertGreater(stats_b["rms"], CARRIER_AUDIBLE)
        # Finite output at the knob's extreme.
        self.assertEqual(stats_b["nonfinite"], 0)


class TimbreRouteTests(RenderTestCase):
    # The third harmonic of the 220 Hz carrier, where the harmonic test measures.
    THIRD_HARMONIC_HZ = 660
    # How much of the carrier's peak the sweep has to move the waveform for the
    # comparison to prove anything.
    SWEEP_AUDIBLE = 0.05

    def render_timbre(self, name: str, *flags: str) -> Path:
        """A modded render of A3 with the voice and the core-timbre hook proven live."""
        return self.render_modded(name, "--note", NOTE_A3, *flags,
                                  hooks=("voice", "timbre"))

    def test_timbre_mod_on_with_index_zero_is_bit_identical_to_pristine(self):
        # Timbre on, with the mod index knob at its default of zero: the route has no
        # depth, so it leaves every timbre sample as the plugin drew it and the render
        # equals the pristine default one. That the toggle does something once there
        # is a depth is the next test's to show.
        pristine = h.render(h.pristine(), self.tmp("pristine.wav"), "--seconds", SECONDS,
                            "--note", NOTE_A3)
        modded = self.render_timbre("modded.wav", "--norm", "osc/timbre_mod=1")
        result = h.compare(pristine, modded)
        self.assertEqual(result["max_abs_diff"], 0)
        self.assertEqual(result["num_diff"], 0)

    def test_timbre_mod_adds_harmonics_when_sweeping(self):
        # FM off on both, so the index knob feeds the timbre route alone, and the
        # timbre knob at zero, its default, where the carrier has no harmonics to
        # speak of. a: the carrier as the plugin makes it (timbre_mod off); b: with
        # the modulator sweeping the fold amount at the full knob (timbre_mod on).
        knobs = ("--norm", "osc/fm=0", "--norm", "osc/timbre=0", "--norm", "osc/index=1")
        a = self.render_timbre("modded-tm-off.wav", *knobs)
        b = self.render_timbre("modded-tm-on.wav", *knobs, "--norm", "osc/timbre_mod=1")

        # The sweep folds the carrier, so its third harmonic appears ...
        amplitude_a = h.tone(a, self.THIRD_HARMONIC_HZ)["amplitude"]
        amplitude_b = h.tone(b, self.THIRD_HARMONIC_HZ)["amplitude"]
        self.assertGreater(amplitude_b, 2 * amplitude_a)
        # ... the two renders really differ, by more than noise ...
        diff = h.compare(a, b)
        self.assertGreater(diff["max_abs_diff"], self.SWEEP_AUDIBLE * h.stats(a)["peak"])
        # ... and the output stays finite.
        self.assertEqual(h.stats(b)["nonfinite"], 0)


if __name__ == "__main__":
    unittest.main()
