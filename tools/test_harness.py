"""Tests for the offline VST3 harness, all against the pristine bundle.

The harness renders the default note (69 at velocity 0.8, 2.0 s) and answers
`stats`, `compare` and `tone` as JSON. Rendered files go into a per-test
temporary directory; nothing outside build/ is written.
"""

import tempfile
import unittest
from pathlib import Path

from tools import harness_cli as h


class HarnessTests(unittest.TestCase):
    def setUp(self) -> None:
        self._scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self._scratch.cleanup)
        self.bundle = str(h.pristine())

    def tmp(self, name: str) -> Path:
        """`name` inside this test's own temporary directory."""
        return Path(self._scratch.name) / name

    def test_info_lists_the_aalto_class(self):
        self.assertIn("Aalto", h.run("info", self.bundle))

    def test_params_lists_stock_parameters(self):
        rows = h.params(self.bundle)
        self.assertGreater(len(rows), 50)
        self.assertTrue(any(h.TITLE["index"] in r["title"] for r in rows),
                        f"no title contains {h.TITLE['index']!r}")

    def test_render_is_audible_and_finite(self):
        wav = h.render(self.bundle, self.tmp("default.wav"))
        s = h.stats(wav)
        self.assertGreater(s["peak"], 0.05)
        self.assertEqual(s["nonfinite"], 0)

    def test_render_is_deterministic(self):
        a = h.render(self.bundle, self.tmp("a.wav"), "--seconds", "1.0")
        b = h.render(self.bundle, self.tmp("b.wav"), "--seconds", "1.0")
        self.assertEqual(h.compare(a, b), {"max_abs_diff": 0.0, "num_diff": 0})

    def test_parameter_lookup_prefers_exact_title_then_substring(self):
        """A key that is an exact title wins; a substring of exactly one title also
        resolves. 'osc/pitch' is also a substring of titles like 'osc/pitch_exp_p', so
        only the exact-title rule can address it; 'drift' matches one title only."""
        rows = h.params(self.bundle)
        self.assertIn("osc/pitch", [r["title"] for r in rows])
        exact = h.render(self.bundle, self.tmp("exact.wav"), "--seconds", "0.5",
                         "--norm", "osc/pitch=0.75")
        self.assertGreater(h.stats(exact)["peak"], 0.01)
        partial = h.render(self.bundle, self.tmp("partial.wav"), "--seconds", "0.5",
                           "--norm", "drift=0.5")
        self.assertGreater(h.stats(partial)["peak"], 0.01)

    def test_render_rejects_unknown_parameter_key_with_candidates(self):
        with self.assertRaises(h.HarnessError) as ctx:
            h.render(self.bundle, self.tmp("bad.wav"), "--seconds", "0.2",
                     "--norm", "no_such_parameter=0.5")
        self.assertIn("osc", str(ctx.exception), "candidates are listed on failure")

    def test_note_and_automation_flags_change_the_render(self):
        default = h.render(self.bundle, self.tmp("default.wav"), "--seconds", "1.0")
        note57 = h.render(self.bundle, self.tmp("note57.wav"), "--seconds", "1.0",
                          "--note", "57:0.8")
        pitchy = h.render(self.bundle, self.tmp("pitch.wav"), "--seconds", "1.0",
                          "--norm", "osc/pitch=0.75")
        self.assertGreater(h.compare(default, note57)["num_diff"], 0)
        self.assertGreater(h.compare(default, pitchy)["num_diff"], 0)
        self.assertGreater(h.stats(note57)["peak"], 0.05)
        self.assertGreater(h.stats(pitchy)["peak"], 0.05)

    def test_params_load_state_reports_saved_values(self):
        """Task 6 reads loaded values: after a render that automated osc/index to 0.5
        and saved the state, `params --load-state` lists that value."""
        state = self.tmp("state.bin")
        h.render(self.bundle, self.tmp("state.wav"), "--seconds", "0.1",
                 "--norm", "osc/index=0.5", "--save-state", str(state))
        rows = h.params(self.bundle, "--load-state", str(state))
        index = [r for r in rows if r["title"] == "osc/index"][0]
        self.assertAlmostEqual(index["normalized"], 0.5, places=6)


if __name__ == "__main__":
    unittest.main()
