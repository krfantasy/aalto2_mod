"""Tests for tools/analyze_probe.py.

The pure helpers (f32, complete, differs, mean, index parsing, choose and
derive_geometry) are tested on small synthetic dumps under a per-test temporary
directory. The end-to-end tests build one valid synthetic probe root in the same
way, run tools/analyze_probe.py as a subprocess, and check that valid dumps still
pass while malformed input fails cleanly with exit status 3 (no traceback).

Nothing here renders audio or reads build/probe, so the tests are fast and do not
depend on the machine having run tools/probe_oscillator.py.
"""

import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from tools import analyze_probe as ap

ROOT = Path(__file__).resolve().parent.parent
SCRIPT = ROOT / "tools" / "analyze_probe.py"


def frame(value: float) -> list[float]:
    """One full dump: the same float repeated FRAME_SAMPLES times."""
    return [value] * ap.FRAME_SAMPLES


def ramp(start: float, end: float) -> list[float]:
    """A full dump rising linearly from `start` to `end`."""
    span = ap.FRAME_SAMPLES - 1
    return [start + (end - start) * i / span for i in range(ap.FRAME_SAMPLES)]


def dump_bytes(values: list[float]) -> bytes:
    return struct.pack(f"<{len(values)}f", *values)


def write_dump(path: Path, values: list[float]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(dump_bytes(values))


class ProbeTestCase(unittest.TestCase):
    def setUp(self) -> None:
        self._scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self._scratch.cleanup)

    def tmp(self, name: str) -> Path:
        """`name` inside this test's own temporary directory."""
        return Path(self._scratch.name) / name


class F32Tests(ProbeTestCase):
    def test_full_frame_round_trips(self) -> None:
        values = [float(i) - 32.0 for i in range(ap.FRAME_SAMPLES)]
        path = self.tmp("core_1_in1.f32")
        path.write_bytes(dump_bytes(values))
        self.assertEqual(ap.f32(path), values)

    def test_missing_file_is_empty(self) -> None:
        self.assertEqual(ap.f32(self.tmp("nope.f32")), [])

    def test_short_long_empty_and_ragged_files_are_rejected(self) -> None:
        cases = {
            "empty": b"",
            "one": dump_bytes([1.0]),
            "ten": dump_bytes([1.0] * 10),
            "sixty_three": dump_bytes([1.0] * 63),
            "sixty_five": dump_bytes([1.0] * 65),
            "ragged": dump_bytes([1.0] * 64)[:-1],
        }
        for name, data in cases.items():
            with self.subTest(name=name):
                path = self.tmp(f"{name}.f32")
                path.write_bytes(data)
                self.assertEqual(ap.f32(path), [])

    def test_directory_is_not_a_dump(self) -> None:
        directory = self.tmp("core_1_in1.f32")
        directory.mkdir()
        self.assertEqual(ap.f32(directory), [])

    def test_nonfinite_frames_are_rejected(self) -> None:
        cases = {
            "nan_first": [float("nan")] + [0.0] * (ap.FRAME_SAMPLES - 1),
            "nan_middle": [0.0] * 17 + [float("nan")] + [0.0] * (ap.FRAME_SAMPLES - 18),
            "nan_last": [0.0] * (ap.FRAME_SAMPLES - 1) + [float("nan")],
            "pos_inf": [0.0] * 31 + [float("inf")] + [0.0] * (ap.FRAME_SAMPLES - 32),
            "neg_inf": [float("-inf")] + [0.0] * (ap.FRAME_SAMPLES - 1),
        }
        for name, values in cases.items():
            with self.subTest(name=name):
                path = self.tmp(f"{name}.f32")
                path.write_bytes(dump_bytes(values))
                self.assertEqual(ap.f32(path), [])


class HelperTests(ProbeTestCase):
    def test_complete_requires_exactly_one_frame(self) -> None:
        self.assertTrue(ap.complete(frame(0.0)))
        self.assertFalse(ap.complete([]))
        self.assertFalse(ap.complete(frame(0.0)[:-1]))
        self.assertFalse(ap.complete(frame(0.0) + [0.0]))

    def test_finite_and_complete_reject_nonfinite(self) -> None:
        self.assertTrue(ap.finite(frame(0.0)))
        self.assertTrue(ap.finite([]))
        self.assertTrue(ap.complete(frame(0.0)))
        for bad in (float("nan"), float("inf"), float("-inf")):
            with self.subTest(bad=bad):
                values = frame(0.0)
                values[9] = bad
                self.assertFalse(ap.finite(values))
                self.assertFalse(ap.complete(values))
                self.assertFalse(ap.complete([bad] + [0.0] * (ap.FRAME_SAMPLES - 1)))

    def test_mean(self) -> None:
        self.assertIsNone(ap.mean([]))
        self.assertEqual(ap.mean([1.0, 2.0, 3.0]), 2.0)
        self.assertEqual(ap.mean(frame(0.5)), 0.5)

    def test_identical_full_buffers_do_not_differ(self) -> None:
        self.assertFalse(ap.differs(frame(0.0), frame(0.0)))
        self.assertFalse(ap.differs(frame(1.25), frame(1.25)))

    def test_full_buffers_differ_past_relative_tolerance(self) -> None:
        a = frame(1.0)
        near = frame(1.0 + 1e-7)
        far = frame(1.0 + 2e-6)
        self.assertFalse(ap.differs(a, near))
        self.assertTrue(ap.differs(a, far))
        one_sample = frame(1.0)
        one_sample[17] += 1e-3
        self.assertTrue(ap.differs(a, one_sample))

    def test_missing_or_short_buffers_are_never_identical(self) -> None:
        full = frame(0.0)
        short = [0.0] * 10
        self.assertTrue(ap.differs([], []))
        self.assertTrue(ap.differs([], full))
        self.assertTrue(ap.differs(full, []))
        self.assertTrue(ap.differs(short, short))
        self.assertTrue(ap.differs(short, full))
        self.assertTrue(ap.differs(full, short))
        self.assertTrue(ap.differs(frame(0.0), frame(0.0)[:1]))

    def test_nonfinite_buffers_are_never_identical(self) -> None:
        zero = frame(0.0)
        for bad in (float("nan"), float("inf"), float("-inf")):
            with self.subTest(bad=bad):
                values = frame(0.0)
                values[0] = bad
                values_last = frame(0.0)
                values_last[-1] = bad
                self.assertTrue(ap.differs(values, values))
                self.assertTrue(ap.differs(values, zero))
                self.assertTrue(ap.differs(zero, values))
                self.assertTrue(ap.differs(values_last, values_last))
                self.assertTrue(ap.differs(values_last, zero))


class IndexTests(ProbeTestCase):
    def probe_with_index(self, text: str | bytes) -> ap.Probe:
        directory = self.tmp("scenario")
        directory.mkdir(exist_ok=True)
        path = directory / "index_param.txt"
        if isinstance(text, bytes):
            path.write_bytes(text)
        else:
            path.write_text(text)
        return ap.Probe(directory)

    def test_valid_lines_and_blank_lines(self) -> None:
        probe = self.probe_with_index(
            "voice 1 0\ncore 1 0\ncore 2 5.5\n\n  voice 3 11  \n")
        parsed = probe.index()
        self.assertEqual(parsed, {
            "voice": {1: 0.0, 3: 11.0},
            "core": {1: 0.0, 2: 5.5},
        })
        self.assertEqual(probe.index_errors, [])

    def test_missing_index_file_is_empty_without_errors(self) -> None:
        probe = ap.Probe(self.tmp("missing"))
        self.assertEqual(probe.index(), {})
        self.assertEqual(probe.index_errors, [])

    def test_malformed_lines_are_recorded_not_raised(self) -> None:
        bad_lines = [
            "core 1",                 # too few fields
            "core 2 0 extra",         # too many fields
            "other 3 0",              # unknown tag
            "core x 0",               # call number is not an integer
            "core -1 0",              # negative call number
            "core 0 0",               # zero call number
            "core 1.5 0",             # non-integer call number
            "core 4 nope",            # index value is not a number
            "core 5 nan",             # non-finite index value
            "voice 6 inf",            # non-finite index value
        ]
        text = "core 1 0\n" + "\n".join(bad_lines) + "\nvoice 3 11\n"
        probe = self.probe_with_index(text)
        parsed = probe.index()
        self.assertEqual(parsed, {"core": {1: 0.0}, "voice": {3: 11.0}})
        self.assertEqual(len(probe.index_errors), len(bad_lines))
        self.assertTrue(any("line 2:" in error for error in probe.index_errors))
        self.assertTrue(any("unknown tag" in error for error in probe.index_errors))
        self.assertTrue(any("not a number" in error for error in probe.index_errors))
        self.assertTrue(any("not finite" in error for error in probe.index_errors))
        # A second call reports the same errors, not accumulated duplicates.
        probe.index()
        self.assertEqual(len(probe.index_errors), len(bad_lines))

    def test_invalid_utf8_is_recorded_not_raised(self) -> None:
        probe = self.probe_with_index(b"\xff\xfe\n")
        self.assertEqual(probe.index(), {})
        self.assertEqual(len(probe.index_errors), 1)
        self.assertIn("cannot read index_param.txt", probe.index_errors[0])

    def test_directory_named_index_is_recorded_not_raised(self) -> None:
        directory = self.tmp("scenario")
        (directory / "index_param.txt").mkdir(parents=True)
        probe = ap.Probe(directory)
        self.assertEqual(probe.index(), {})
        self.assertEqual(len(probe.index_errors), 1)


class ProbeDirectoryTests(ProbeTestCase):
    def test_file_discovery_ignores_stray_names(self) -> None:
        directory = self.tmp("scenario")
        directory.mkdir()
        write_dump(directory / "core_12_in1.f32", frame(0.0))
        write_dump(directory / "core_13_carrier.f32", frame(0.0))
        write_dump(directory / "voice_11_row0.f32", frame(0.0))
        write_dump(directory / "voice_12_row0.f32", frame(0.0))
        (directory / "core_bad_x.f32").write_bytes(b"")
        (directory / "core_12_notes.txt").write_text("not a dump")
        probe = ap.Probe(directory)
        self.assertEqual(probe.core_calls, {12, 13})
        self.assertEqual(probe.voice_calls, {11, 12})
        self.assertEqual(probe.last_core_call(), 13)
        self.assertEqual(probe.core(12, "in1"), frame(0.0))
        self.assertEqual(probe.core(99, "in1"), [])
        self.assertEqual(probe.row(11, "row0"), frame(0.0))


class ChooseTests(ProbeTestCase):
    def make_static_block(self, directory: Path) -> None:
        """A complete block: voices 1,3,5,7 (block 0), core calls 1..8."""
        directory.mkdir(parents=True, exist_ok=True)
        for voice in (1, 3, 5, 7):
            for name in ap.ROW_NAMES:
                write_dump(directory / f"voice_{voice}_{name}.f32", frame(0.0))
        for call in range(1, 9):
            for name in ap.CORE_NAMES:
                write_dump(directory / f"core_{call}_{name}.f32", frame(0.0))

    def test_distinguishable_voice_is_read(self) -> None:
        directory = self.tmp("distinguishable")
        self.make_static_block(directory)
        # The sounding voice is 5: it alone has a larger row5; its last core call is 6.
        write_dump(directory / "voice_5_row5.f32", frame(0.25))
        write_dump(directory / "voice_5_row0.f32", frame(0.75))
        write_dump(directory / "core_6_in1.f32", frame(0.5))
        probe = ap.Probe(directory)
        choice = ap.choose(probe, 8, 4, 2)
        self.assertEqual(choice.voice, 5)
        self.assertEqual(choice.call, 6)
        self.assertEqual(choice.rows["row5"], frame(0.25))
        self.assertEqual(choice.rows["row0"], frame(0.75))
        self.assertEqual(choice.core["in1"], frame(0.5))
        self.assertIn("sounding voice 5", choice.note)

    def test_no_complete_block_reads_last_core_call(self) -> None:
        directory = self.tmp("partial")
        directory.mkdir()
        write_dump(directory / "voice_9_row0.f32", frame(0.0))
        write_dump(directory / "voice_9_row5.f32", frame(0.0))
        write_dump(directory / "core_10_in1.f32", frame(0.25))
        probe = ap.Probe(directory)
        choice = ap.choose(probe, 8, 4, 2)
        self.assertIsNone(choice.voice)
        self.assertEqual(choice.call, 10)
        self.assertEqual(choice.rows, {})
        self.assertEqual(choice.core["in1"], frame(0.25))
        self.assertEqual(choice.core["carrier"], [])
        self.assertIn("no complete host block", choice.note)

    def test_missing_partial_and_disagreeing_buffers_are_not_shared(self) -> None:
        directory = self.tmp("shared")
        self.make_static_block(directory)
        # All four last calls agree on in1, but in2 differs, in3 is short for one
        # voice, and in4 is missing from one call: only in1 is a shared value.
        for call in (2, 4, 6, 8):
            write_dump(directory / f"core_{call}_in1.f32", frame(0.125))
            write_dump(directory / f"core_{call}_in2.f32", frame(0.5))
            write_dump(directory / f"core_{call}_in3.f32", frame(0.25))
            write_dump(directory / f"core_{call}_in4.f32", frame(0.75))
        write_dump(directory / "core_6_in2.f32", frame(0.625))
        write_dump(directory / "core_6_in3.f32", [0.25] * 10)
        (directory / "core_4_in4.f32").unlink()
        # All rows agree except row1, which is short at voice 3.
        for voice in (1, 3, 5, 7):
            for name in ap.ROW_NAMES:
                write_dump(directory / f"voice_{voice}_{name}.f32", frame(0.5))
        write_dump(directory / "voice_3_row1.f32", [0.5] * 32)
        probe = ap.Probe(directory)
        choice = ap.choose(probe, 8, 4, 2)
        self.assertIsNone(choice.voice)
        self.assertEqual(choice.call, 2)
        self.assertEqual(choice.core["in1"], frame(0.125))
        self.assertEqual(choice.core["in2"], [])
        self.assertEqual(choice.core["in3"], [])
        self.assertEqual(choice.core["in4"], [])
        self.assertEqual(choice.rows["row0"], frame(0.5))
        self.assertEqual(choice.rows["row1"], [])
        self.assertIn("no distinguishable sounding voice", choice.note)
        self.assertIn("left empty", choice.note)


class GeometryTests(ProbeTestCase):
    def write_index(self, directory: Path, core: list[int], voice: list[int]) -> None:
        directory.mkdir(parents=True, exist_ok=True)
        lines = [f"core {n} 0" for n in core] + [f"voice {n} 0" for n in voice]
        (directory / "index_param.txt").write_text("\n".join(lines) + "\n")

    def test_full_render_derives_8_4_2(self) -> None:
        directory = self.tmp("base")
        self.write_index(directory, list(range(1, 1209)), list(range(1, 1208, 2)))
        geometry = ap.derive_geometry({"base": ap.Probe(directory)})
        self.assertEqual(geometry, {"base": (1208, 604, (8, 4, 2))})

    def test_missing_or_short_index_derives_none(self) -> None:
        missing = self.tmp("missing")
        short = self.tmp("short")
        self.write_index(short, [1, 2], [1])
        geometry = ap.derive_geometry({
            "missing": ap.Probe(missing),
            "short": ap.Probe(short),
        })
        self.assertEqual(geometry, {
            "missing": (0, 0, None),
            "short": (2, 1, None),
        })

    def test_malformed_lines_do_not_break_geometry_but_are_recorded(self) -> None:
        directory = self.tmp("base")
        self.write_index(directory, list(range(1, 1209)), list(range(1, 1208, 2)))
        with (directory / "index_param.txt").open("a") as file:
            file.write("core 1209 oops\n")
        probe = ap.Probe(directory)
        geometry = ap.derive_geometry({"base": probe})
        self.assertEqual(geometry, {"base": (1208, 604, (8, 4, 2))})
        self.assertEqual(len(probe.index_errors), 1)


def build_probe_root(root: Path) -> None:
    """Writes one minimal but complete valid probe root for all 11 scenarios.

    The geometry lines form 8 core calls and 4 voice invocations per 151 host
    blocks. Static scenarios dump one complete voice block (voices 1,3,5,7 and
    core calls 1..8, with the sounding voice 5 in pitch); timbre_step dumps
    calls 1..200 of in1..in6 only, with in2 moving from call 193.
    """
    base_rows = {
        "row0": 0.0, "row1": 1.0, "row2": 0.0, "row3": 0.0,
        "row4": 0.0, "row5": 220.0 / 48000.0, "row6": 0.0, "row7": 0.0,
    }
    row_overrides = {
        "ratio": {"row1": 8.0},
        "index": {"row3": 11.0},
        "index_half": {"row3": 5.5},
        "timbre": {"row4": 1.0},
        "timbre_half": {"row4": 0.5},
        "shape": {"row7": 0.72},
        "noise": {"row0": 0.5},
        "offset": {"row2": 0.0033333},
    }
    base_core = {
        "carrier": 0.5, "mod": -0.25, "in1": 220.0 / 48000.0,
        "in2": 0.0, "in3": 0.02, "in4": 0.03, "in5": 0.04, "in6": 0.05,
        "in7": 0.06, "in8": 0.07, "in9": 0.08,
    }
    for scenario in ap.SCENARIOS:
        directory = root / scenario
        directory.mkdir(parents=True, exist_ok=True)
        reading = {"index": 11.0, "index_half": 5.5}.get(scenario, 0.0)
        lines = [f"core {n} {reading:.9g}" for n in range(1, 1209)]
        lines += [f"voice {n} {reading:.9g}" for n in range(1, 1208, 2)]
        (directory / "index_param.txt").write_text("\n".join(lines) + "\n")

        if scenario == "timbre_step":
            for call in range(1, 201):
                for name in ("in1", "in2", "in3", "in4", "in5", "in6"):
                    if name != "in2":
                        values = frame(base_core[name])
                    elif call < 193:
                        values = frame(0.0)
                    elif call % 2 == 1:
                        values = ramp(0.001, 0.010)
                    else:
                        values = ramp(0.011, 0.020)
                    write_dump(directory / f"core_{call}_{name}.f32", values)
            continue

        rows = dict(base_rows)
        rows.update(row_overrides.get(scenario, {}))
        core = dict(base_core)
        if scenario == "pitch":
            core["in1"] = 440.0 / 48000.0
        elif scenario == "timbre":
            core["in2"] = 1.0
        elif scenario == "timbre_half":
            core["in2"] = 0.5
        for voice in (1, 3, 5, 7):
            voice_rows = dict(rows)
            if scenario == "pitch" and voice == 5:
                voice_rows["row5"] = 440.0 / 48000.0
            for row, value in voice_rows.items():
                write_dump(directory / f"voice_{voice}_{row}.f32", frame(value))
        for call in range(1, 9):
            for name, value in core.items():
                write_dump(directory / f"core_{call}_{name}.f32", frame(value))


class EndToEndTests(unittest.TestCase):
    """Runs tools/analyze_probe.py on a synthetic root built under a temp dir."""

    @classmethod
    def setUpClass(cls) -> None:
        cls._scratch = tempfile.TemporaryDirectory()
        cls.root = Path(cls._scratch.name) / "probe"
        build_probe_root(cls.root)
        cls.out = Path(cls._scratch.name) / "results.md"

    @classmethod
    def tearDownClass(cls) -> None:
        cls._scratch.cleanup()

    def run_analysis(self, probe_root: Path | None = None) -> tuple[int, str, str, Path]:
        out = self.out
        result = subprocess.run(
            [sys.executable, str(SCRIPT), "--probe-root", str(probe_root or self.root),
             "--out", str(out)],
            cwd=ROOT, capture_output=True, text=True, timeout=60,
        )
        return result.returncode, result.stdout, result.stderr, out

    def save(self, *paths: Path) -> dict[Path, bytes]:
        return {path: path.read_bytes() for path in paths}

    def restore(self, saved: dict[Path, bytes]) -> None:
        for path, data in saved.items():
            path.write_bytes(data)

    def test_valid_synthetic_root_passes(self) -> None:
        code, stdout, stderr, out = self.run_analysis()
        self.assertEqual(code, 0, msg=f"stdout:\n{stdout}\nstderr:\n{stderr}")
        self.assertEqual(stderr, "")
        self.assertIn("6 passed, 0 failed", stdout)
        self.assertTrue(out.is_file())
        self.assertIn("PASS 1:", stdout)
        self.assertIn("PASS 2:", stdout)
        self.assertIn("PASS 3:", stdout)
        self.assertIn("PASS 4:", stdout)
        self.assertIn("PASS 5:", stdout)
        self.assertIn("PASS 6:", stdout)
        # timbre_step has no voice rows and dumps only in1..in6, so its unused
        # buffers show as "-" rather than failing the run.
        table = {line.split("|")[1].strip(): [c.strip() for c in line.split("|")[2:-1]]
                 for line in stdout.splitlines() if line.startswith("| ")}
        timbre_step_column = ap.SCENARIOS.index("timbre_step")
        self.assertNotEqual(table["in2"][timbre_step_column], "-")
        for name in ("in7", "in8", "in9", "carrier", "mod", "row0", "row5"):
            self.assertEqual(table[name][timbre_step_column], "-", msg=name)

    def test_missing_unused_buffer_shows_dash_and_still_passes(self) -> None:
        # pitch/in2 is not used by any assertion; its absence must only blank the
        # table cell.
        path = self.root / "pitch" / "core_6_in2.f32"
        saved = self.save(path)
        try:
            path.unlink()
            code, stdout, stderr, _ = self.run_analysis()
            self.assertEqual(code, 0, msg=f"stdout:\n{stdout}\nstderr:\n{stderr}")
            self.assertEqual(stderr, "")
            self.assertIn("6 passed, 0 failed", stdout)
            row = next(line for line in stdout.splitlines() if line.startswith("| in2 |"))
            cells = [cell.strip() for cell in row.split("|")[2:-1]]
            self.assertEqual(cells[ap.SCENARIOS.index("pitch")], "-")
        finally:
            self.restore(saved)

    def test_missing_required_buffer_fails_assertion_1_cleanly(self) -> None:
        path = self.root / "base" / "core_2_in2.f32"
        saved = self.save(path)
        try:
            path.unlink()
            code, stdout, stderr, _ = self.run_analysis()
            self.assertEqual(code, 3, msg=f"stdout:\n{stdout}\nstderr:\n{stderr}")
            self.assertNotIn("Traceback", stderr + stdout)
            self.assertIn("FAIL 1:", stdout)
            self.assertIn("base/in2", stdout)
        finally:
            self.restore(saved)

    def test_short_required_buffer_fails_assertion_1_cleanly(self) -> None:
        path = self.root / "base" / "core_2_in2.f32"
        saved = self.save(path)
        try:
            path.write_bytes(dump_bytes([0.0] * 10))
            code, stdout, stderr, _ = self.run_analysis()
            self.assertEqual(code, 3, msg=f"stdout:\n{stdout}\nstderr:\n{stderr}")
            self.assertNotIn("Traceback", stderr + stdout)
            self.assertIn("FAIL 1:", stdout)
            self.assertIn("base/in2", stdout)
        finally:
            self.restore(saved)

    def test_nonfinite_required_in_buffer_fails_cleanly(self) -> None:
        # NaN is the dangerous case: a mean-only assertion 2 would read NaN and
        # pass ("abs(nan - knob) > tol" is False). NaN and +/-Inf must all fail
        # assertion 1 clearly and never appear in a PASS cell.
        paths = [self.root / "timbre" / f"core_{call}_in2.f32" for call in (2, 4, 6, 8)]
        saved = self.save(*paths)
        try:
            for bad in (float("nan"), float("inf"), float("-inf")):
                with self.subTest(bad=bad):
                    values = frame(1.0)
                    values[5] = bad
                    for path in paths:
                        write_dump(path, values)
                    code, stdout, stderr, _ = self.run_analysis()
                    self.assertEqual(code, 3, msg=f"stdout:\n{stdout}\nstderr:\n{stderr}")
                    self.assertEqual(stderr, "")
                    self.assertNotIn("Traceback", stdout)
                    self.assertIn("FAIL 1:", stdout)
                    self.assertIn("timbre/in2", stdout)
                    self.assertIn("non-finite", stdout)
                    self.assertNotIn("PASS 1:", stdout)
                    self.assertNotIn("PASS 2:", stdout)
                    for line in stdout.splitlines():
                        if line.startswith("- PASS"):
                            self.assertNotIn("nan", line.lower())
                            self.assertNotIn("inf", line.lower())
                    row = next(line for line in stdout.splitlines()
                               if line.startswith("| in2 |"))
                    cells = [cell.strip() for cell in row.split("|")[2:-1]]
                    self.assertEqual(cells[ap.SCENARIOS.index("timbre")], "-")
        finally:
            self.restore(saved)

    def test_assertion_2_checks_every_sample_not_only_the_mean(self) -> None:
        # Mean is exactly 1.0 (matching knob 1.0), but two samples are 0.02 off.
        paths = [self.root / "timbre" / f"core_{call}_in2.f32" for call in (2, 4, 6, 8)]
        saved = self.save(*paths)
        try:
            values = [1.0] * ap.FRAME_SAMPLES
            values[0] = 0.98
            values[1] = 1.02
            for path in paths:
                write_dump(path, values)
            code, stdout, stderr, _ = self.run_analysis()
            self.assertEqual(code, 3, msg=f"stdout:\n{stdout}\nstderr:\n{stderr}")
            self.assertNotIn("Traceback", stderr + stdout)
            self.assertIn("PASS 1:", stdout)
            self.assertIn("FAIL 2:", stdout)
            self.assertIn("2 of 64 samples outside", stdout)
        finally:
            self.restore(saved)

    def test_short_timbre_step_buffer_fails_assertion_3_cleanly(self) -> None:
        path = self.root / "timbre_step" / "core_194_in2.f32"
        saved = self.save(path)
        try:
            path.write_bytes(dump_bytes(ramp(0.011, 0.020)[:32]))
            code, stdout, stderr, _ = self.run_analysis()
            self.assertEqual(code, 3, msg=f"stdout:\n{stdout}\nstderr:\n{stderr}")
            self.assertNotIn("Traceback", stderr + stdout)
            self.assertIn("FAIL 3:", stdout)
            self.assertIn("call(s) 194", stdout)
        finally:
            self.restore(saved)

    def test_nonfinite_timbre_step_buffer_fails_assertion_3_cleanly(self) -> None:
        path = self.root / "timbre_step" / "core_195_in2.f32"
        saved = self.save(path)
        try:
            for bad in (float("nan"), float("inf"), float("-inf")):
                with self.subTest(bad=bad):
                    values = ramp(0.001, 0.010)
                    values[10] = bad
                    write_dump(path, values)
                    code, stdout, stderr, _ = self.run_analysis()
                    self.assertEqual(code, 3, msg=f"stdout:\n{stdout}\nstderr:\n{stderr}")
                    self.assertEqual(stderr, "")
                    self.assertNotIn("Traceback", stdout)
                    self.assertIn("FAIL 3:", stdout)
                    self.assertIn("non-finite", stdout)
                    self.assertIn("call(s) 195", stdout)
                    self.assertNotIn("PASS 3:", stdout)
                    for line in stdout.splitlines():
                        if line.startswith("- PASS"):
                            self.assertNotIn("nan", line.lower())
                            self.assertNotIn("inf", line.lower())
        finally:
            self.restore(saved)

    def test_nonconsecutive_timbre_step_calls_fail_assertion_3_cleanly(self) -> None:
        paths = [self.root / "timbre_step" / f"core_100_{name}.f32"
                 for name in ("in1", "in2", "in3", "in4", "in5", "in6")]
        saved = self.save(*paths)
        moved = [path.with_name(path.name.replace("core_100_", "core_1000_"))
                 for path in paths]
        try:
            for path, target in zip(paths, moved):
                path.rename(target)
            code, stdout, stderr, _ = self.run_analysis()
            self.assertEqual(code, 3, msg=f"stdout:\n{stdout}\nstderr:\n{stderr}")
            self.assertNotIn("Traceback", stderr + stdout)
            self.assertIn("FAIL 3:", stdout)
            self.assertIn("not consecutive", stdout)
        finally:
            for target in moved:
                target.unlink(missing_ok=True)
            for path, data in saved.items():
                path.write_bytes(data)

    def test_malformed_index_line_fails_assertion_4_without_traceback(self) -> None:
        path = self.root / "base" / "index_param.txt"
        saved = self.save(path)
        try:
            with path.open("a") as file:
                file.write("this is not an index line\n")
            code, stdout, stderr, out = self.run_analysis()
            self.assertEqual(code, 3, msg=f"stdout:\n{stdout}\nstderr:\n{stderr}")
            self.assertNotIn("Traceback", stderr + stdout)
            self.assertIn("FAIL 4:", stdout)
            self.assertIn("malformed index_param.txt", stdout)
            self.assertTrue(out.is_file())
        finally:
            self.restore(saved)

    def test_missing_probe_root_exits_3_cleanly(self) -> None:
        out = self.out
        code, stdout, stderr, _ = self.run_analysis(probe_root=self.tmp_missing())
        self.assertEqual(code, 3, msg=f"stdout:\n{stdout}\nstderr:\n{stderr}")
        self.assertNotIn("Traceback", stderr + stdout)
        self.assertIn("FAIL 1:", stdout)
        self.assertTrue(out.is_file())

    def tmp_missing(self) -> Path:
        return Path(self._scratch.name) / "does-not-exist"


if __name__ == "__main__":
    unittest.main()
