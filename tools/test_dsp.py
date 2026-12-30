"""Integration tests for the DSP routes of the mod: the FM gate, the AM route and the
timbre route.

With osc/fm off, the voice hook has the oscillator called with a copy of its input
rows in which row 3, the mod index, is zero; the plugin's own rows stay as it filled
them. The mod index knob reaches the oscillator only through that row, so with the
gate closed the modulation oscillator no longer reaches the carrier's pitch: the full
index knob then sounds exactly like an index of zero. With osc/fm on, the default,
the hook copies nothing and writes nothing.

With osc/am on, the after-core hook crossfades the carrier the oscillator core has
just written toward the carrier times the modulator, `carrier * ((1 - r) + r * mod)`.
r is the route's mod depth, as it always was: the index row over the full knob, 0…1.
The plugin's own ml::Vactrol smooths it, run as the oscillator runs its own for the
FM: stepped through the plugin's block form, once per voice block over the whole row,
and tuned for the host rate; its value is r. It rises in under a millisecond and,
switched off, falls to half in 7 ms, a tenth in 48 ms and a hundredth in 424 ms, and
then tails off for seconds without ever being exactly zero; the render is
bit-identical to the one with the route off again about thirteen seconds after the
switch-off. Read from the rendered audio, the route's depth after its switch-off is
what the plugin's own vactrol stands at on that depth, to within a per cent
(test_am_release_is_the_vactrols_release). The mod index knob is the depth (index
0 is dry, the full knob is a pure ring modulation). With osc/am off, the default, the
hook writes nothing while its vactrol is at zero, and with the knob at zero it has
nothing to modulate: both renders are bit-identical to the pristine plugin.

With osc/timbre_mod on, the core-timbre hook adds the modulator to the carrier's fold
amount, `clamp(timbre + r * mod, 0, 1)`, around the position of the timbre knob
and with the mod index knob as the depth (at the full knob the fold amount swings the
knob's whole range to either side), r the same vactrol's value, on the same curve.
With osc/timbre_mod off, the default, the hook writes nothing while its vactrol is at
zero, and with the mod index knob at zero it has nothing to modulate: both renders are
bit-identical to the pristine plugin.

The depth of both routes is the mod index as the plugin hands it to the oscillator, not
the knob alone: whatever is patched into the mod index drives the AM and the timbre route
as it drives the FM. The patcher tests patch envelope 2 into the mod index, with the knob
itself at zero and FM off, and the routes follow the envelope.

The edge tests switch a route's toggle in a held note, at eight instants from 0.5 s on,
and hold the largest step between two samples around each edge to the largest step of
the two steady sounds the edge goes between. The FM edges are the plugin's own
smoothing's work, on the input row that the gate zeroes in its copy or lets through as
it is; the AM and timbre edges are the mod's vactrol crossfade, the AM ones at 44.1 and
96 kHz as well as at the default 48 kHz. Five of the six edges
make no step larger than the waveform's own. The sixth, timbre switched on at the full
mod index, is a transient up to 2.68 times the waveform's own step: the vactrol rises
in under a millisecond, too quickly to hide the change of waveform itself. Its test
holds the transient to what was measured, not to the click bound.

Knob positions are always set with --norm: in this plugin plain == normalized for
every host parameter (0..1), so `--norm osc/index=1` is the full knob.

Scratch files (the WAVs and the mod's log) go into a per-test temporary directory;
nothing inside the repository is written except under build/.
"""

import array
import statistics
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

# ---- The mod index as the patch leaves it -------------------------------------------------------
#
# A cord from envelope 2's output to the mod index inlet. The envelope is set to rise to
# its full level and stay there, so that the index row rises from zero to 20 in the first
# 25 ms of the note and stands (measured). The cord's amount is `osc/index_p`: at 1 the
# row reads 20, and at its default of 0.5 the cord adds nothing.
ENV2_TO_INDEX = ((15, 25),)
ENVELOPE_2 = ("--norm", "env2/attack=0.02", "--norm", "env2/decay=0.02",
              "--norm", "env2/sustain=1", "--norm", "env2/level=1")
# The windows that show a route following the envelope: the first two milliseconds of
# the note, where the index row is still near zero, and a stretch after it has settled.
ENVELOPE_EARLY = (0.0, 0.002)
ENVELOPE_LATE = (0.2, 0.45)
# How much of a render's peak a route has to move the waveform for a comparison of
# its renders to prove anything.
ROUTE_AUDIBLE = 0.05
# How small the difference between the two renders at the start of the note has to be
# against the one after the envelope's rise, for the route to be following the envelope.
ENVELOPE_EARLY_SHARE = 0.05

# ---- A route's release, read from the rendered audio -------------------------------------------
#
# With osc/ratio at zero the modulator stands still, and at 48 kHz it holds at about
# -0.978 for as long as the test needs. The AM route's carrier is then the dry carrier
# times (1 - r (1 - m)): a pure fade, and the route's depth r reads straight off the two
# renders. At 44.1 and 96 kHz the modulator does not stand still there, so the handle
# is 48 kHz's alone; that the curve is the same at every rate is dsp_tests.cpp's to hold.
STILL_MODULATOR = ("--norm", "osc/ratio=0")

# ---- A toggle edge in a held note -------------------------------------------------------------
#
# A toggle switched during a held note. The largest step between two samples is taken
# over a window that begins EDGE_WINDOW[0] seconds before the edge and ends EDGE_WINDOW[1]
# seconds after it: long enough to hold the whole of a rise, which is over in under a
# millisecond, and the fast part of a release, which is below a tenth in 73 ms and steps
# more softly from there on.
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
# How much larger than the steady step the largest step around an edge may be for the
# edge to pass for no click. Measured with the mod index at full, as a multiple of the
# steady step: over the eight instants, and in brackets at most over 48 instants
# spanning two cycles of the carrier. FM on 1.006 and off 0.996; AM on 0.984 to 0.995
# [0.995], off 0.998 [0.998]; timbre off 1.081 to 1.162 [1.162]. The largest is 1.162,
# so 1.25 leaves about a twelfth of headroom above it, and is still three times below a
# click as large as the signal itself (0.4 there, against a steady step of 0.065).
EDGE_MARGIN = 1.25
# The bound of the one edge the click bound is not for, timbre switched on. The
# waveform itself changes when the modulator starts sweeping the fold amount, and a
# rise that is 63 per cent done in its first ten samples spreads that change rather
# than hiding it. Measured as above: 2.683 at 0.5 s, 0.984 to 1.379 at the other
# seven instants, and 2.683 is also the most over the 48. So 3.0 leaves about a tenth
# of headroom above it. It is still under switching outright, with no crossfade at all:
# 0.15 to 4.40 at these eight instants (4.38 at most over the 48), where the vactrol
# takes the AM edges from 0.77 to 5.69 [5.94] down to under 1.
TIMBRE_ON_MARGIN = 3.0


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

    def render_modded(self, name: str, *flags: str, hooks=("voice",), rate: int = None,
                      seconds: str = SECONDS) -> Path:
        """A render of the modded bundle with the mod's log on, at the host rate `rate`
        when one is given and at the harness's default of 48 kHz otherwise, and
        `seconds` long.

        The log proves the hooks were live: the gate is the voice hook's work, the
        AM route is the after-core hook's and its display the am-meter hook's, the
        timbre route the core-timbre hook's and its display the timbre-meter hook's,
        and a hook that did not install ("skip voice", "skip after-core", "skip
        timbre", "skip timbre-meter", "skip am-meter": a word mismatch or a protection
        failure) renders bit-identical too, so the sound alone could not tell.
        """
        log = self.tmp(f"{Path(name).stem}.log")
        at_rate = ("--rate", str(rate)) if rate is not None else ()
        wav = h.render(h.modded(), self.tmp(name), "--seconds", seconds, *at_rate, *flags,
                       env={"AALTO2MOD_LOG": str(log)})
        installed = log.read_text().splitlines()
        for hook in hooks:
            self.assertIn(f"installed {hook}", installed)
        return wav

    # The two edges of a toggle, as (its name, the sound the render starts as, the
    # toggle's value before the switch, its value after): switched on in a note that
    # started without it, and switched off in a note that started with it.
    EDGE_ON = ("on", "off", 0, 1)
    EDGE_OFF = ("off", "on", 1, 0)

    def assert_toggle_edge(
        self, route: str, toggle: str, render, directions: tuple, margin: float, verdict: str
    ) -> None:
        """Renders `route` with its `toggle` switched during a held note, in each of
        `directions` and at every instant of EDGE_INSTANTS, and holds the largest step
        around each edge to the steady step, by `margin`. An edge over it fails, with
        `verdict` as the reason.

        `render` is the modded render of the route's class: it proves the hooks the
        route needs live and takes the flags given here. Every render has the mod index
        full and the harness's defaults otherwise (48 kHz, block 64, note 69).
        """
        full_index = ("--norm", "osc/index=1")
        # The two steady sounds the edges go between.
        rate, off = read_wav(render(f"edge-{route}-off.wav", *full_index, "--norm", f"{toggle}=0"))
        rate, on = read_wav(render(f"edge-{route}-on.wav", *full_index, "--norm", f"{toggle}=1"))
        sounds = {"off": off, "on": on}

        # The reference is the larger of the two steady sounds' own largest steps. It
        # belongs to an audible sound; of silence the ratios below would say nothing.
        steady = max(largest_step(off, rate, *STEADY_OFF_WINDOW),
                     largest_step(on, rate, *STEADY_ON_WINDOW))
        self.assertGreater(steady, EDGE_AUDIBLE,
                           f"the steady sounds of {route} are too quiet to compare with")

        # The edges, one per entry of `directions`.
        for switched, starts_as, from_value, to_value in directions:
            start = sounds[starts_as]
            ratios = []
            for k, at in enumerate(EDGE_INSTANTS):
                _, edge = read_wav(render(f"edge-{route}-switched-{switched}-{k}.wav", *full_index,
                                          "--norm", f"{toggle}={from_value}",
                                          "--norm", f"{toggle}={to_value}@{at}"))
                # The edge render is the sound it starts as, bit for bit, up to the
                # window: the change reaches the plugin at the edge and nowhere before
                # it ...
                window_start = 2 * frames(rate, at + EDGE_WINDOW[0])
                self.assertTrue(edge[:window_start] == start[:window_start],
                                f"the {route} render with the toggle switched {switched} at "
                                f"{at:.4f} s is not the steady sound it starts as")
                # ... and after the window it has left that sound: the toggle did switch.
                self.assertGreater(largest_difference(edge, start, rate, *STEADY_ON_WINDOW),
                                   EDGE_AUDIBLE, f"the {route} toggle switched {switched} at "
                                   f"{at:.4f} s changed nothing")
                ratios.append(largest_step(edge, rate, at + EDGE_WINDOW[0], at + EDGE_WINDOW[1]) / steady)

            worst = max(ratios)
            print(f"{route} toggle switched {switched} at {len(ratios)} instants from "
                  f"{EDGE_INSTANTS[0]} s: largest step {worst * steady:.6f}, {worst:.3f} times the "
                  f"steady step {steady:.6f} (at most {margin})")
            self.assertLessEqual(worst, margin, f"the {route} toggle switched {switched} at "
                                 f"{EDGE_INSTANTS[ratios.index(worst)]:.4f} s {verdict}")

    def assert_toggle_edge_makes_no_click(self, route: str, toggle: str, render,
                                          directions: tuple = (EDGE_ON, EDGE_OFF)) -> None:
        """The edges in `directions` of `route`'s `toggle`, each held to EDGE_MARGIN."""
        self.assert_toggle_edge(route, toggle, render, directions, EDGE_MARGIN, "makes a click")

    # ---- A route and the mod index as the patch leaves it ---------------------------------------

    def patched_index(self, amount: str = "1") -> tuple[str, ...]:
        """Flags that patch envelope 2 into the mod index, with the cord's amount at
        `amount`, and make the envelope rise to its full level in the first 25 ms of the
        note. The harness loads the state a flag names before it applies any other."""
        state = getattr(self, "_patched_state", None)
        if state is None:
            state = self._patched_state = h.state_with_cords(
                self.tmp("env2-to-index.state"), *ENV2_TO_INDEX)
        return ("--load-state", str(state), "--norm", f"osc/index_p={amount}", *ENVELOPE_2)

    def assert_patch_reaches_the_index(self) -> None:
        """The cord is live in the patched state: with FM on, the vendor's plugin sounds
        the envelope on the carrier's pitch, where with the cord's amount at its default
        it does not. This is what the routes are held to."""
        centred = h.render(h.pristine(), self.tmp("patch-centred.wav"), "--seconds", SECONDS,
                           *self.patched_index("0.5"))
        live = h.render(h.pristine(), self.tmp("patch-live.wav"), "--seconds", SECONDS,
                        *self.patched_index())
        self.assertGreater(h.compare(centred, live)["max_abs_diff"], KNOB_AUDIBLE)

    def assert_route_follows_the_envelope(self, route: str, render, name: str, *knobs: str
                                          ) -> tuple[Path, Path]:
        """The route `route` runs at the depth of the index row, knob or patch.

        `knobs` are to take FM off and leave the mod index knob at zero, so that the
        route has nothing of the knob's own. a: the sound with the route off; b: with it
        on, while the envelope patched into the mod index rises. The two are close while
        the index row still is, and apart once the envelope has risen. With the cord's
        amount at its default, where the row is the knob's zero again, the route switched
        on changes nothing. Returns a and b.
        """
        patch = self.patched_index()
        self.assert_patch_reaches_the_index()
        a = render(f"{name}-off.wav", *knobs, *patch, "--norm", f"{route}=0")
        b = render(f"{name}-on.wav", *knobs, *patch, "--norm", f"{route}=1")
        c = render(f"{name}-centred.wav", *knobs, *self.patched_index("0.5"),
                   "--norm", f"{route}=1")
        self.assertEqual(h.stats(b)["nonfinite"], 0)

        # The route follows the envelope: the two renders differ hardly at all in the
        # first two milliseconds, where the index row is still near zero, and clearly
        # once the envelope has risen.
        rate, samples_a = read_wav(a)
        _, samples_b = read_wav(b)
        early = largest_difference(samples_a, samples_b, rate, *ENVELOPE_EARLY)
        late = largest_difference(samples_a, samples_b, rate, *ENVELOPE_LATE)
        self.assertGreater(late, ROUTE_AUDIBLE * h.stats(a)["peak"],
                           f"the {route} route did not follow the envelope patched into "
                           f"the mod index")
        self.assertLess(early, ENVELOPE_EARLY_SHARE * late,
                        f"the {route} route did not follow the envelope as it rose")

        # With the cord adding nothing the row is the knob's zero: the route has nothing
        # to modulate, and its render is the one with the route off, bit for bit.
        result = h.compare(a, c)
        self.assertEqual(result["max_abs_diff"], 0)
        self.assertEqual(result["num_diff"], 0)
        return a, b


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
    # The host rates the AM edges are measured at besides the default. A route's vactrol
    # is tuned from the rate the running plugin has given its oscillator, and the edges
    # are to be the same at each. Measured as a multiple of the steady step over the
    # eight instants: at 44.1 kHz on 0.990 to 0.999 and off 0.999; at 96 kHz on 0.995
    # to 0.999 and off 0.998.
    OTHER_RATES = (44100, 96000)

    def render_am(self, name: str, *flags: str, rate: int = None) -> Path:
        """A modded render of A3 with the voice, the after-core and the am-meter hook
        proven live."""
        return self.render_modded(name, "--note", NOTE_A3, *flags,
                                  hooks=("voice", "after-core", "am-meter"), rate=rate)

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
        # Both edges are the mod's own vactrol crossfade: up in under a millisecond,
        # down to a tenth in 48 ms, and bit for bit dry again about thirteen seconds
        # after the switch. Neither moves the carrier by more than the larger step of the two
        # sounds it goes between, the dry carrier and the ring-modulated one. Switched
        # outright, with no crossfade, the same edges step up to 5.7 times that.
        self.assert_toggle_edge_makes_no_click("am", "osc/am", self.render_am)

    def test_am_toggle_edges_at_other_host_rates_make_no_click(self):
        # The same two edges at 44.1 and 96 kHz. The vactrol is tuned for the rate the
        # plugin is running at, and stepped once per host sample, so in time it moves
        # as it does at 48 kHz, and neither edge is more of a step there.
        for rate in self.OTHER_RATES:
            with self.subTest(rate=rate):
                render_at_rate = lambda name, *flags: self.render_am(name, *flags, rate=rate)
                self.assert_toggle_edge_makes_no_click(
                    f"am at {rate} Hz", "osc/am", render_at_rate
                )

    def test_am_release_is_the_vactrols_release(self):
        # The route switched off in a held note releases on the plugin's own vactrol
        # curve, on the route's depth. FM is off, so that the index knob feeds the route
        # alone, and the modulator
        # stands still (osc/ratio 0): the route's carrier is then the dry one times
        # (1 - r (1 - m)), a pure fade, and its depth r reads straight off the two
        # renders. With the default modulator, which swings from sample to sample, it
        # could not be told from the modulator.
        knobs = ("--norm", "osc/fm=0", *STILL_MODULATOR, "--norm", "osc/index=1")
        off = self.render_am("modded-am-still-off.wav", *knobs, "--norm", "osc/am=0")
        switched = self.render_am("modded-am-still-switched.wav", *knobs, "--norm", "osc/am=1",
                                  "--norm", "osc/am=0@0.5")
        self.assertEqual(h.stats(switched)["nonfinite"], 0)
        rate, dry = read_wav(off)
        _, faded = read_wav(switched)

        # The plugin's output lags its oscillator by a block: the carrier the route
        # wrote at host sample s of the switch-off's block is heard at frame s + 64.
        switch = frames(rate, 0.5) + 64

        def left(samples, first, count):
            return samples[2 * first:2 * (first + count):2]

        # What the modulator stands at, m: the ring-modulated carrier over the dry one,
        # once the route has settled, as the median over half a second. It has to be
        # well away from 1, or the route would have nothing to show and r nothing to
        # read; at 48 kHz it stands at about -0.978.
        settled = [x / d for x, d in zip(left(faded, switch - 9600, 9600 - 64),
                                         left(dry, switch - 9600, 9600 - 64)) if abs(d) > 0.05]
        modulator = statistics.median(settled)
        self.assertLess(modulator, -0.9)
        self.assertGreater(modulator, -1.05)
        # That is a route at its full depth: before the switch-off the two renders are
        # far apart, and the depth read at the last frame before the switch is the full
        # knob, to the hair the vactrol rests short of it.
        self.assertGreater(largest_difference(faded, dry, rate, 0.2, 0.45), 0.1)

        # The route's depth at `frame`: from the dry carrier there, or at the last of
        # the three frames before it where it is clear of zero, where the quotient is
        # well defined. The depth moves by a fifth of a per cent a frame at its
        # quickest, so that is within the tolerance below.
        def depth_at(frame: float) -> float:
            for back in range(4):
                carrier = dry[2 * (frame - back)]
                if abs(carrier) > 0.005:
                    return (1 - faded[2 * (frame - back)] / carrier) / (1 - modulator)
            self.fail(f"the dry carrier is at zero around frame {frame}")

        self.assertAlmostEqual(depth_at(frames(rate, 0.5) - 1), 1.0, delta=0.002)

        # What the plugin's own vactrol stands at after n host samples of a release
        # from the full depth, on a depth of 0…1: its block form called in its pristine
        # binary (dsp_tests.cpp has the table). The ends of the six core calls after the
        # switch-off, 32 host samples each ...
        for call, vactrol in ((1, 0.938105345), (2, 0.880041897), (3, 0.825571954),
                              (4, 0.774473608), (5, 0.726537883), (6, 0.681569159)):
            self.assertAlmostEqual(depth_at(switch + 32 * call - 1), vactrol,
                                   delta=0.01 * vactrol, msg=f"core call {call}")
        # ... and the ends of blocks down the tail: 10.7 ms, 25.3 ms, 33.3 ms, 73.3 ms,
        # 134.7 ms and 449.3 ms after the switch-off.
        for block, vactrol in ((7, 0.375962585), (18, 0.181805432), (24, 0.141520992),
                               (54, 0.0663347542), (100, 0.0357593447), (336, 0.00930956285)):
            self.assertAlmostEqual(depth_at(switch + 64 * (block + 1) - 1), vactrol,
                                   delta=0.01 * vactrol, msg=f"block {block}")

        # So it is the plugin's release, slow and slowing: half the depth is gone 8 ms
        # after the switch-off, and a tenth is left at 48 ms.
        self.assertAlmostEqual(depth_at(switch + 64 * 6 - 1), 0.465695918, delta=0.005)
        self.assertAlmostEqual(depth_at(switch + 64 * 37 - 1), 0.0977212861, delta=0.001)

    def test_am_route_follows_the_mod_index_as_patched(self):
        # The depth of the route is the mod index as the plugin hands it to the
        # oscillator. With envelope 2 patched into the mod index, the knob at zero and FM
        # off, the ring modulation follows the envelope, where before it stayed dry
        # because the knob itself was at zero.
        a, b = self.assert_route_follows_the_envelope(
            "osc/am", self.render_am, "modded-am-patched", "--norm", "osc/fm=0",
            "--norm", "osc/index=0")
        # Where the envelope has risen the index row is past the full knob, and the ring
        # modulation takes the carrier's fundamental away, as the knob's own full depth
        # does (the first 20 ms of the note sound before the envelope has risen).
        amplitude_a = h.tone(a, CARRIER_HZ)["amplitude"]
        amplitude_b = h.tone(b, CARRIER_HZ)["amplitude"]
        self.assertGreater(amplitude_a, CARRIER_AUDIBLE)
        self.assertLess(amplitude_b, RING_RESIDUAL * amplitude_a)


class TimbreRouteTests(RenderTestCase):
    # The third harmonic of the 220 Hz carrier, where the harmonic test measures.
    THIRD_HARMONIC_HZ = 660
    # How much of the carrier's peak the sweep has to move the waveform for the
    # comparison to prove anything.
    SWEEP_AUDIBLE = ROUTE_AUDIBLE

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

    def test_timbre_toggle_off_in_a_held_note_makes_no_click(self):
        # The off edge is the mod's own vactrol release, as the AM one: the sweep is
        # back toward the knob's position in a few tens of milliseconds, and bit for
        # bit there again about fifteen seconds after the switch, the knob being at
        # the bottom of its range by default. The reference is the larger step of the
        # two sounds the release goes between.
        self.assert_toggle_edge_makes_no_click("timbre", "osc/timbre_mod", self.render_timbre,
                                               directions=(self.EDGE_OFF,))

    def test_timbre_toggle_on_in_a_held_note_is_a_bounded_transient(self):
        # The on edge is the vactrol's rise, 63 per cent of it in its first ten
        # samples. That hides a crossfade of one waveform into another, as with AM, but
        # not a change of the waveform itself: at the full mod index the fold amount
        # starts following the modulator, and the step of that is left at up to 2.683
        # times the waveform's own. What this pins is that the rise is the plugin's and
        # is there: the transient stays within TIMBRE_ON_MARGIN, where switching
        # outright reads up to 4.40.
        self.assert_toggle_edge("timbre", "osc/timbre_mod", self.render_timbre, (self.EDGE_ON,),
                                TIMBRE_ON_MARGIN,
                                "is a larger transient than the vactrol's rise leaves")

    def test_timbre_route_follows_the_mod_index_as_patched(self):
        # The depth of the route is the mod index as the plugin hands it to the
        # oscillator. With envelope 2 patched into the mod index, the knob at zero and FM
        # off, the sweep follows the envelope, where before it stayed still because the
        # knob itself was at zero. The timbre meter that moves the dial is folded from
        # this sweep's own buffer (osc_state_tests.cpp), so it goes where the sweep goes.
        a, b = self.assert_route_follows_the_envelope(
            "osc/timbre_mod", self.render_timbre, "modded-tm-patched", "--norm", "osc/fm=0",
            "--norm", "osc/index=0", "--norm", "osc/timbre=0")
        # Where the envelope has risen the index row is past the full knob, and the sweep
        # folds the carrier as the knob's own full depth does.
        amplitude_a = h.tone(a, self.THIRD_HARMONIC_HZ)["amplitude"]
        amplitude_b = h.tone(b, self.THIRD_HARMONIC_HZ)["amplitude"]
        self.assertGreater(amplitude_b, 2 * amplitude_a)


class RouteTailTests(RenderTestCase):
    """What is left of a route long after it was switched off in a held note.

    The plugin's vactrol has no cut-off, and neither has a route's: after the fall of
    its first tens of milliseconds its depth tails off for seconds, and never comes
    back to exactly zero. The route goes on writing all the while, and its writes stop
    reaching the output once they are under a bit of it: from then on its render is the
    one with the route off, bit for bit. Measured at 48 kHz with FM off and the mod
    index full, the switch-off at 0.5 s; the residuals are under the dry sound's peak.
    """

    # Long enough for the last of the two routes to be bit for bit dry again: the last
    # frame that differs is 15.0 s after the switch-off, 15.5 s into the render.
    LONG_SECONDS = "16"
    # Every 49th frame is looked at for the residual of a second: the tail is smooth,
    # and a whole second is 96,000 samples.
    STRIDE = 98

    def assert_tail(self, route: str, render, dry_again_from: float, residual_under) -> None:
        """`render` renders the modded plugin with the hook of `route` proven live.
        `dry_again_from` is the second from which the render with `route` switched off
        at 0.5 s is the render with it off, bit for bit. `residual_under` holds, for
        windows of a second, how far under the dry sound's peak the larger of the two
        renders' difference is."""
        knobs = ("--norm", "osc/fm=0", "--norm", "osc/index=1")
        off = render("tail-off.wav", *knobs, "--norm", f"{route}=0")
        switched = render("tail-switched.wav", *knobs, "--norm", f"{route}=1",
                          "--norm", f"{route}=0@0.5")
        rate, dry = read_wav(off)
        _, tail = read_wav(switched)

        # From `dry_again_from` on, the two renders are the same, bit for bit.
        first = 2 * frames(rate, dry_again_from)
        self.assertEqual(tail[first:], dry[first:])

        # Before that, what is left of the route is far under the sound, and sinking.
        peak = h.stats(off)["peak"]
        self.assertGreater(peak, 0.1)
        for start, end, under in residual_under:
            lo, hi = 2 * frames(rate, start), 2 * frames(rate, end)
            residual = max(abs(x - y) for x, y in zip(dry[lo:hi:self.STRIDE], tail[lo:hi:self.STRIDE]))
            self.assertLess(residual, peak * 10 ** (-under / 20), f"{route}, {start} to {end} s")

        # And the route was on before the switch: the two renders were far apart.
        self.assertGreater(largest_difference(tail, dry, rate, 0.2, 0.45), 0.1)

    def test_am_is_dry_again_thirteen_seconds_after_the_switch_off(self):
        # Measured: the residual is 36 dB under the sound in the second after the
        # switch-off, 69 dB under in the fifth and 110 dB under in the tenth, where it
        # has nearly stopped sinking; the last frame that differs is 12.6 s after the
        # switch, 13.1 s into the render.
        self.assert_tail(
            "osc/am",
            lambda name, *flags: self.render_modded(
                name, *flags, seconds=self.LONG_SECONDS, hooks=("voice", "after-core")),
            dry_again_from=13.2,
            residual_under=((1, 2, 30), (4, 5, 60), (9, 10, 100)),
        )

    def test_timbre_is_dry_again_fifteen_seconds_after_the_switch_off(self):
        # The timbre knob at the bottom of its range, its default, where the waveshaper
        # is at its most sensitive to the fold amount: the pristine plugin's output
        # moves by about four times a timbre of 0.001. So this tail is the louder of the
        # two. Measured: 17 dB under the sound in the second after the switch-off, 49 dB
        # under in the fifth and 91 dB under in the tenth; the last frame that differs
        # is 15.0 s after the switch.
        self.assert_tail(
            "osc/timbre_mod",
            lambda name, *flags: self.render_modded(
                name, *flags, seconds=self.LONG_SECONDS,
                hooks=("voice", "timbre", "timbre-meter")),
            dry_again_from=15.6,
            residual_under=((1, 2, 12), (4, 5, 40), (9, 10, 80)),
        )


if __name__ == "__main__":
    unittest.main()
