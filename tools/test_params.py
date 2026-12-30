"""Integration tests for the three mod parameters: osc/fm, osc/am and osc/timbre_mod.

The params hook sits in the plugin's constructor right after buildSynthParameters()
has filled the description vector: it appends the three descriptions and lets the
constructor's own loop register them, so the host lists them like stock parameters,
with the defaults osc/fm 1.0, osc/am 0.0, osc/timbre_mod 0.0.

With the default states the mod must change nothing: the modded render stays bit-identical
to the pristine one for the default patch, at 44.1 and 48 kHz, and for a patch with
several knobs away from their defaults. And the vendor's plugin must still load the
states the modded one saves: that is what tools/restore_original.sh leaves the user
with.
"""

import tempfile
import unittest
from pathlib import Path

from tools import harness_cli
from tools.harness_cli import compare, modded, params, pristine, render

# The three new parameters and their stock-shaped defaults.
NEW_PARAMS = {"osc/fm": 1.0, "osc/am": 0.0, "osc/timbre_mod": 0.0}
# The eight hooks, by the name each one logs when it is installed.
HOOKS = ("params", "voice", "after-core", "timbre", "timbre-meter", "am-meter", "osc-ui",
         "move-list")
# A patch away from the default on five knobs: three of the oscillator, and two of an
# envelope. With the toggles at their defaults the mod must leave it as it finds it.
MOVED_KNOBS = ("--norm", "osc/timbre=0.7", "--norm", "osc/noise=0.3", "--norm", "osc/waveshape=0.1",
               "--norm", "env1/attack=0.4", "--norm", "env1/sustain=0.9")


def parse_params(text: str) -> list[dict]:
    """The TSV rows the harness prints for `params`: id, title, normalized, plain."""
    rows = []
    for line in text.splitlines():
        fields = line.split("\t")
        if len(fields) != 4:
            raise AssertionError(f"unexpected params line: {line!r}")
        rows.append({"id": int(fields[0]), "title": fields[1],
                     "normalized": float(fields[2]), "plain": float(fields[3])})
    return rows


class ParamsTests(unittest.TestCase):
    def setUp(self) -> None:
        self._scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self._scratch.cleanup)
        self.log = self.tmp("aalto2mod.log")

    def tmp(self, name: str) -> Path:
        """`name` inside this test's own temporary directory: a path that does not exist yet."""
        return Path(self._scratch.name) / name

    def test_mod_lists_three_new_params_with_stock_defaults(self):
        # The log proves the hook installed: a word mismatch or a protection failure
        # logs a "skip params" line instead, and the rows below would miss the three.
        rows = parse_params(harness_cli.run("params", str(modded()),
                                            env={"AALTO2MOD_LOG": str(self.log)}))
        self.assertIn("installed params", self.log.read_text())
        by_title = {row["title"]: row for row in rows}
        for title, default in NEW_PARAMS.items():
            self.assertIn(title, by_title)
            self.assertAlmostEqual(by_title[title]["normalized"], default, places=6)
            self.assertAlmostEqual(by_title[title]["plain"], default, places=6)

    def test_stock_params_are_unchanged(self):
        pristine_rows = params(pristine())
        modded_rows = params(modded())
        stock = {row["id"]: row for row in modded_rows if row["title"] not in NEW_PARAMS}
        self.assertEqual(len(stock) + len(NEW_PARAMS), len(modded_rows))
        self.assertEqual(stock, {row["id"]: row for row in pristine_rows})

    def test_toggle_states_survive_state_round_trip(self):
        state = self.tmp("state.bin")
        render(modded(), self.tmp("s.wav"), "--seconds", "0.1",
               "--norm", "osc/fm=0", "--norm", "osc/am=1", "--save-state", str(state))
        by_title = {row["title"]: row for row in params(modded(), "--load-state", str(state))}
        self.assertAlmostEqual(by_title["osc/fm"]["normalized"], 0.0, places=6)
        self.assertAlmostEqual(by_title["osc/am"]["normalized"], 1.0, places=6)

    def render_modded_proving_the_hooks(self, name: str, *flags: str) -> Path:
        """A modded render with the mod's log on, and the proof that all eight hooks were
        live during it.

        Without the log a skipped hook ("skip voice", "skip after-core", "skip timbre",
        "skip timbre-meter", "skip am-meter", "skip osc-ui", "skip move-list": a word
        mismatch or a
        protection failure) would fail nothing, because an unpatched plugin renders
        bit-identical too. The osc-ui and move-list hooks are only installed here: no
        editor is opened, so the view that both hook is never built. The timbre-meter
        and am-meter hooks run in every block, with nothing to store while no editor asks
        for meters.
        """
        log = self.tmp(f"{Path(name).stem}.log")
        wav = render(modded(), self.tmp(name), *flags, env={"AALTO2MOD_LOG": str(log)})
        installed = log.read_text().splitlines()
        for hook in HOOKS:
            self.assertIn(f"installed {hook}", installed)
        return wav

    def assert_bit_identical(self, a: Path, b: Path) -> None:
        result = compare(a, b)
        self.assertEqual(result["max_abs_diff"], 0)
        self.assertEqual(result["num_diff"], 0)

    def test_default_render_is_bit_identical_to_pristine(self):
        a = render(pristine(), self.tmp("pristine.wav"))
        b = self.render_modded_proving_the_hooks("modded.wav")
        self.assert_bit_identical(a, b)

    def test_default_render_is_bit_identical_to_pristine_at_44_1_khz(self):
        # Live may run at 44.1 kHz. The hooks keep no rate of their own, and at 44.1 kHz
        # too the default render is the pristine one, bit for bit.
        rate = ("--rate", "44100")
        a = render(pristine(), self.tmp("pristine.wav"), *rate)
        b = self.render_modded_proving_the_hooks("modded.wav", *rate)
        # Rendered at the rate asked for, so that this is the 44.1 kHz comparison.
        self.assertEqual(harness_cli.stats(a)["frames"], 2 * 44100)
        self.assert_bit_identical(a, b)

    def test_a_patch_with_several_knobs_moved_is_bit_identical_to_pristine(self):
        # With the toggles at their defaults the hooks write nothing, whatever the patch
        # is. The default patch alone would not show it: there the mod index is zero,
        # and a hook that wrote the wrong thing would often write zeros over zeros.
        a = render(pristine(), self.tmp("pristine.wav"), *MOVED_KNOBS)
        b = self.render_modded_proving_the_hooks("modded.wav", *MOVED_KNOBS)
        self.assert_bit_identical(a, b)
        # The comparison is of a patch that is not the default one.
        default = render(pristine(), self.tmp("default.wav"))
        self.assertGreater(compare(default, a)["num_diff"], 0)

    def test_pristine_plugin_loads_a_state_saved_by_the_modded_one(self):
        # After tools/restore_original.sh the vendor's plugin meets the presets that
        # were saved with the mod. It has to load them: the stock part comes through,
        # the three parameters of the mod are ignored, and the sound is the stock sound
        # of the patch.
        state = self.tmp("state.bin")
        # Saved by the modded plugin, with the three toggles off their defaults and one
        # stock knob moved.
        render(modded(), self.tmp("modded.wav"), "--seconds", "0.1",
               "--norm", "osc/fm=0", "--norm", "osc/am=1", "--norm", "osc/timbre_mod=1",
               "--norm", "osc/index=0.5", "--save-state", str(state))

        # It loads. Every stock row is what the modded plugin reads from the same state,
        # and the three of the mod are not there.
        stock = {row["id"]: row for row in params(pristine(), "--load-state", str(state))}
        self.assertTrue(all(row["title"] not in NEW_PARAMS for row in stock.values()))
        modded_rows = params(modded(), "--load-state", str(state))
        self.assertEqual(stock, {row["id"]: row for row in modded_rows if row["title"] not in NEW_PARAMS})
        self.assertAlmostEqual(next(row["normalized"] for row in stock.values()
                                    if row["title"] == "osc/index"), 0.5, places=6)

        # The sound is the stock sound of that patch: the same render as with the state
        # of the same patch saved by the vendor's plugin itself. (A knob set from the
        # command line reaches the plugin after the warm-up block, a loaded state
        # before it, so that render is not one to compare with.)
        stock_state = self.tmp("stock-state.bin")
        render(pristine(), self.tmp("saving.wav"), "--seconds", "0.1", "--norm", "osc/index=0.5",
               "--save-state", str(stock_state))
        self.assertEqual(params(pristine(), "--load-state", str(stock_state)), list(stock.values()))
        with_state = render(pristine(), self.tmp("with-state.wav"), "--load-state", str(state))
        with_stock_state = render(pristine(), self.tmp("with-stock-state.wav"), "--load-state",
                                  str(stock_state))
        self.assert_bit_identical(with_state, with_stock_state)
        # ... and a render that is not the default patch: the stock knob came through.
        default = render(pristine(), self.tmp("default.wav"))
        self.assertGreater(compare(default, with_stock_state)["num_diff"], 0)


if __name__ == "__main__":
    unittest.main()
