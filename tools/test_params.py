"""Integration tests for the three mod parameters: osc/fm, osc/am and osc/timbre_mod.

The params hook sits in the plugin's constructor right after buildSynthParameters()
has filled the description vector: it appends the three descriptions and lets the
constructor's own loop register them, so the host lists them like stock parameters,
with the defaults osc/fm 1.0, osc/am 0.0, osc/timbre_mod 0.0.

With the default states the mod must change nothing: the default render stays
bit-identical to the pristine one.
"""

import tempfile
import unittest
from pathlib import Path

from tools import harness_cli
from tools.harness_cli import compare, modded, params, pristine, render

# The three new parameters and their stock-shaped defaults.
NEW_PARAMS = {"osc/fm": 1.0, "osc/am": 0.0, "osc/timbre_mod": 0.0}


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

    def test_default_render_is_bit_identical_to_pristine(self):
        # The log proves that all five hooks were live during the modded render.
        # Without it a skipped hook ("skip voice", "skip after-core", "skip timbre",
        # "skip osc-ui": a word mismatch or a protection failure) would fail nothing,
        # because an unpatched plugin renders bit-identical too. The osc-ui hook is only
        # installed here: no editor is opened, so makeOscWidgets never runs.
        log = self.tmp("aalto2mod.log")
        a = render(pristine(), self.tmp("pristine.wav"))
        b = render(modded(), self.tmp("modded.wav"), env={"AALTO2MOD_LOG": str(log)})
        installed = log.read_text().splitlines()
        for hook in ("params", "voice", "after-core", "timbre", "osc-ui"):
            self.assertIn(f"installed {hook}", installed)
        result = compare(a, b)
        self.assertEqual(result["max_abs_diff"], 0)
        self.assertEqual(result["num_diff"], 0)


if __name__ == "__main__":
    unittest.main()
