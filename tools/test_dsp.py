"""Integration tests for the DSP routes of the mod: the FM gate, the AM route and the
timbre route.

With osc/fm off, the voice hook has the oscillator called with a copy of its input
rows in which row 3, the mod index, is zero; the plugin's own rows stay as it filled
them. The mod index knob reaches the oscillator only through that row, so with the
gate closed the modulation oscillator no longer reaches the carrier's pitch: the full
index knob then sounds exactly like an index of zero. With osc/fm on, the default,
the hook copies nothing and writes nothing.

With osc/am on, the after-core hook crossfades the carrier the oscillator core has
just written toward the carrier times the modulator, `carrier * ((1 - r) + r * mod)`,
with r smoothed vactrol-style — up in about three milliseconds, down in about ten —
and the mod index knob as the depth (index 0 is dry,
the full knob is a pure ring modulation). With osc/am off, the default, the hook
writes nothing, and with the knob at zero it has nothing to modulate: both renders
are bit-identical to the pristine plugin.

With osc/timbre_mod on, the core-timbre hook adds the modulator to the carrier's fold
amount, `clamp(timbre + r * mod, 0, 1)`, around the position of the timbre knob
and with the mod index knob as the depth (at the full knob the fold amount swings the
knob's whole range to either side), r smoothed like the AM one. With osc/timbre_mod
off, the default, the hook writes nothing, and with the mod index knob at zero it has
nothing to modulate: both renders are bit-identical to the pristine plugin.

A toggle switched during a held note makes no click. The last test of each route
switches its toggle in a held note, in both directions and at eight instants from 0.5 s
on, and holds the largest step between two samples around each edge to the largest step
of the two steady sounds the edge goes between. The AM and timbre edges are the mod's
own crossfade; the FM edges are the plugin's smoother's work, on the input row that the
gate zeroes in its copy or lets through as it is.

Knob positions are always set with --norm: in this plugin plain == normalized for
every host parameter (0..1), so `--norm osc/index=1` is the full knob.

Scratch files (the WAVs and the mod's log) go into a per-test temporary directory;
nothing inside the repository is written except under build/.
"""

import array
import struct
import sys
import tempfile
import unittest
from pathlib import Path

from tools import harness_cli as h

# Long enough for the pitch modulation of a full index knob to show, and for an edge
# at 0.5 s with the window after it and a steady stretch on either side.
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

# ---- A toggle edge in a held note -------------------------------------------------------------
#
# A toggle switched during a held note. The largest step between two samples is taken
# over a window that begins EDGE_WINDOW[0] seconds before the edge and ends EDGE_WINDOW[1]
# seconds after it: long enough to hold the whole of a crossfade out (about 145 ms
# from the switch to exactly dry).
EDGE_WINDOW = (-0.005, 0.15)
# When the toggle is switched: at 0.5 s, and at each of the seven 64-frame blocks after
# it, 1.33 ms apart at 48 kHz. Where a switch falls in the carrier's cycle matters when
# the switch is a jump rather than a crossfade: the jump's size depends on the phase, and
# at some phases it is below the sound's own step. Measured with the mod's crossfade made
# instantaneous (the smoother bypassed): at 0.5 s alone the AM edges read
# 0.994 and 0.999 times the steady step, as they do when they are crossfades, and over
# the eight instants 4.4 times; the timbre edges 2.6 times. The eight instants span
# 9.3 ms, two cycles of the 220 Hz carrier.
EDGE_INSTANTS = tuple(0.5 + k / 750 for k in range(8))
# Where the two steady sounds' own largest steps are taken: away from the note's attack
# and from the edge, the sound with the toggle off in the first half of the second and
# the sound with it on in the second half.
STEADY_OFF_WINDOW = (0.2, 0.45)
STEADY_ON_WINDOW = (0.7, 0.95)
# The floor under which a sound is silence here. The steady step has to be above it, and
# the sound after the edge has to differ from the one before by more than it: only then
# do the steps measured in the window belong to an edge between two audible sounds.
EDGE_AUDIBLE = 1e-3
# How much larger than the steady step the largest step around an edge may be. Measured
# with the mod index at full, as a multiple of the steady step and over the eight
# instants: FM 0.996 to 1.006, AM 0.995 to 0.999, timbre 1.005 to 1.012. The largest is
# 1.012, so 1.25 leaves about a quarter of headroom above it, and is still five times
# below a click as large as the signal itself (0.4 there, against a steady step of 0.065).
EDGE_MARGIN = 1.25


def read_wav(wav) -> tuple[int, array.array]:
    """The sample rate and the interleaved samples of a WAV file the harness wrote.

    The wave module reads PCM only, so the file's chunks are walked here: 32-bit float,
    two channels per frame, little-endian.
    """
    data = Path(wav).read_bytes()
    rate, samples = 0, array.array("f")
    offset = 12  # past "RIFF", the size and "WAVE"
    while offset + 8 <= len(data):
        size = struct.unpack_from("<I", data, offset + 4)[0]
        kind = data[offset:offset + 4]
        if kind == b"fmt ":
            fmt = struct.unpack_from("<HHIIHH", data, offset + 8)
            if (fmt[0], fmt[1], fmt[5]) != (3, 2, 32):
                raise ValueError(f"{wav}: not 32-bit float stereo")
            rate = fmt[2]
        elif kind == b"data":
            samples = array.array("f")
            samples.frombytes(data[offset + 8:offset + 8 + size])
            if sys.byteorder != "little":
                samples.byteswap()
        offset += 8 + size + (size & 1)  # chunks are padded to an even size
    if rate == 0 or len(samples) == 0:
        raise ValueError(f"{wav}: no fmt chunk with a sample rate, or no samples")
    return rate, samples


def frames(rate: int, seconds: float) -> int:
    """The first frame at or after `seconds`: where the harness applies a change that
    is scheduled for that time."""
    return round(seconds * rate)


def channels_between(samples: array.array, rate: int, start: float, end: float):
    """The samples of the left and the right channel from `start` to `end` seconds."""
    first, last = frames(rate, start), frames(rate, end)
    return samples[2 * first:2 * last:2], samples[2 * first + 1:2 * last:2]


def largest_step(samples: array.array, rate: int, start: float, end: float) -> float:
    """The largest absolute change from one sample to the next, in either channel,
    between `start` and `end` seconds: the size of a click, where there is one."""
    return max(abs(later - earlier)
               for channel in channels_between(samples, rate, start, end)
               for earlier, later in zip(channel, channel[1:]))


def largest_difference(a: array.array, b: array.array, rate: int, start: float,
                       end: float) -> float:
    """The largest absolute difference between two renders, sample against sample in
    either channel, between `start` and `end` seconds."""
    return max(abs(x - y)
               for left, right in zip(channels_between(a, rate, start, end),
                                      channels_between(b, rate, start, end))
               for x, y in zip(left, right))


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
        AM route is the after-core hook's, the timbre route the core-timbre hook's and
        its display the timbre-meter hook's, and a hook that did not install ("skip
        voice", "skip after-core", "skip timbre", "skip timbre-meter": a word mismatch
        or a protection failure) renders bit-identical too, so the sound alone could
        not tell.
        """
        log = self.tmp(f"{Path(name).stem}.log")
        wav = h.render(h.modded(), self.tmp(name), "--seconds", SECONDS, *flags,
                       env={"AALTO2MOD_LOG": str(log)})
        installed = log.read_text().splitlines()
        for hook in hooks:
            self.assertIn(f"installed {hook}", installed)
        return wav

    def assert_toggle_edge_makes_no_click(self, route: str, toggle: str, render) -> None:
        """Renders `route` with its `toggle` switched during a held note, both ways and
        at every instant of EDGE_INSTANTS, and holds the largest step around each edge
        to the steady step.

        `render` is the modded render of the route's class: it proves the hooks the
        route needs live and takes the flags given here. Every render has the mod index
        full and the harness's defaults otherwise (48 kHz, block 64, note 69).
        """
        full_index = ("--norm", "osc/index=1")
        # The two steady sounds the edge goes between.
        rate, off = read_wav(render(f"edge-{route}-off.wav", *full_index, "--norm", f"{toggle}=0"))
        rate, on = read_wav(render(f"edge-{route}-on.wav", *full_index, "--norm", f"{toggle}=1"))

        # The reference is the larger of the two steady sounds' own largest steps. It
        # belongs to an audible sound; of silence the ratios below would say nothing.
        steady = max(largest_step(off, rate, *STEADY_OFF_WINDOW),
                     largest_step(on, rate, *STEADY_ON_WINDOW))
        self.assertGreater(steady, EDGE_AUDIBLE,
                           f"the steady sounds of {route} are too quiet to compare with")

        # The edge, in both directions: switched on in a note that started without it,
        # and switched off in a note that started with it.
        for switched, starts_as, from_value, to_value in (("on", off, 0, 1), ("off", on, 1, 0)):
            ratios = []
            for k, at in enumerate(EDGE_INSTANTS):
                _, edge = read_wav(render(f"edge-{route}-switched-{switched}-{k}.wav", *full_index,
                                          "--norm", f"{toggle}={from_value}",
                                          "--norm", f"{toggle}={to_value}@{at}"))
                # The edge render is the sound it starts as, bit for bit, up to the
                # window: the change reaches the plugin at the edge and nowhere before
                # it ...
                window_start = 2 * frames(rate, at + EDGE_WINDOW[0])
                self.assertTrue(edge[:window_start] == starts_as[:window_start],
                                f"the {route} render with the toggle switched {switched} at "
                                f"{at:.4f} s is not the steady sound it starts as")
                # ... and after the window it has left that sound: the toggle did switch.
                self.assertGreater(largest_difference(edge, starts_as, rate, *STEADY_ON_WINDOW),
                                   EDGE_AUDIBLE, f"the {route} toggle switched {switched} at "
                                   f"{at:.4f} s changed nothing")
                ratios.append(largest_step(edge, rate, at + EDGE_WINDOW[0], at + EDGE_WINDOW[1]) / steady)

            worst = max(ratios)
            print(f"{route} toggle switched {switched} at {len(ratios)} instants from "
                  f"{EDGE_INSTANTS[0]} s: largest step {worst * steady:.6f}, {worst:.3f} times the "
                  f"steady step {steady:.6f} (at most {EDGE_MARGIN})")
            self.assertLessEqual(worst, EDGE_MARGIN, f"the {route} toggle switched {switched} at "
                                 f"{EDGE_INSTANTS[ratios.index(worst)]:.4f} s makes a click")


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

    def test_fm_toggle_edge_in_a_held_note_makes_no_click(self):
        # The FM edges are not the mod's crossfade. The gate has the oscillator called
        # with its input minus the index row when it closes, and with its input as it is
        # when it opens; the plugin's own smoother makes that a fade of about 20 ms out
        # and about 2 ms in. What this pins is that the gate adds no step of its own on
        # top of that. At the full index the FM sound's own step is the larger one, so
        # it is the reference.
        self.assert_toggle_edge_makes_no_click("fm", "osc/fm", self.render_modded)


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

    def test_am_toggle_edge_in_a_held_note_makes_no_click(self):
        # Both edges are the mod's own vactrol crossfade: in over about three
        # milliseconds, out over about ten, to exactly dry after about 145 ms. The
        # reference is the
        # larger step of the two sounds the crossfade goes between, the dry carrier
        # and the ring-modulated one.
        self.assert_toggle_edge_makes_no_click("am", "osc/am", self.render_am)


class TimbreRouteTests(RenderTestCase):
    # The third harmonic of the 220 Hz carrier, where the harmonic test measures.
    THIRD_HARMONIC_HZ = 660
    # How much of the carrier's peak the sweep has to move the waveform for the
    # comparison to prove anything.
    SWEEP_AUDIBLE = 0.05

    def render_timbre(self, name: str, *flags: str) -> Path:
        """A modded render of A3 with the voice and the core-timbre hook proven live, and
        the timbre-meter hook that shows the route on the timbre dial."""
        return self.render_modded(name, "--note", NOTE_A3, *flags,
                                  hooks=("voice", "timbre", "timbre-meter"))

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

    def test_timbre_toggle_edge_in_a_held_note_makes_no_click(self):
        # Both edges are the mod's own vactrol crossfade, as the AM ones: in over
        # about three milliseconds, out over about ten, to exactly the knob's position.
        # The
        # reference is the larger step of the two sounds the crossfade goes between.
        self.assert_toggle_edge_makes_no_click("timbre", "osc/timbre_mod", self.render_timbre)


if __name__ == "__main__":
    unittest.main()
