"""Tests for the offline VST3 harness.

The harness renders the default note (69 at velocity 0.8, 2.0 s) and answers
`stats`, `compare` and `tone` as JSON. Rendered files go into a per-test
temporary directory; nothing outside build/ is written. Synthetic WAVs and
invalid CLI flags are checked without loading the plugin.
"""

import json
import math
import struct
import tempfile
import unittest
from pathlib import Path

from tools import harness_cli as h


# --- synthetic WAV helpers ---------------------------------------------------------------

# WAVE_FORMAT_EXTENSIBLE SubFormat GUID for IEEE float (KSDATAFORMAT_SUBTYPE_IEEE_FLOAT),
# in the little-endian byte order it has on disk.
IEEE_FLOAT_GUID = bytes.fromhex("0300000000001000800000aa00389b71")


def f32(*values) -> bytes:
    """Float32 sample data. `int` entries are raw 32-bit patterns (to pin NaN payloads and
    infinities exactly); `float` entries are packed as IEEE float32."""
    raw = bytearray()
    for value in values:
        raw += struct.pack("<I", value) if isinstance(value, int) else struct.pack("<f", value)
    return bytes(raw)


def chunk(tag: bytes, payload: bytes, pad: bool = True) -> bytes:
    """A RIFF chunk. Odd payloads get the RIFF pad byte unless `pad` is False."""
    assert len(tag) == 4
    out = tag + struct.pack("<I", len(payload)) + payload
    if pad and len(payload) % 2:
        out += b"\x00"
    return out


def fmt_payload(*, format_tag=3, channels=2, rate=48000, bits=32, block_align=None,
                byte_rate=None, extensible=False, subformat=IEEE_FLOAT_GUID,
                extension_size=22, valid_bits=32, channel_mask=3) -> bytes:
    """A WAVEFORMATEX / WAVEFORMATEXTENSIBLE payload with consistent defaults."""
    if block_align is None:
        block_align = channels * bits // 8
    if byte_rate is None:
        byte_rate = rate * block_align
    payload = struct.pack("<HHIIHH", format_tag, channels, rate, byte_rate, block_align, bits)
    if extensible:
        payload += struct.pack("<HHI", extension_size, valid_bits, channel_mask) + subformat
    return payload


def wav_bytes(data: bytes, *, fmt=None, extra=(), rate=48000) -> bytes:
    """A complete RIFF/WAVE file: fmt, any extra (tag, payload) chunks, then data."""
    if fmt is None:
        fmt = fmt_payload(rate=rate)
    body = b"WAVE" + chunk(b"fmt ", fmt)
    for tag, payload in extra:
        body += chunk(tag, payload)
    body += chunk(b"data", data)
    return b"RIFF" + struct.pack("<I", len(body)) + body


def riff(body: bytes) -> bytes:
    """Wrap already-built chunks in a RIFF/WAVE container with a correct size field."""
    return b"RIFF" + struct.pack("<I", 4 + len(body)) + b"WAVE" + body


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
        self.assertEqual(h.compare(a, b),
                         {"max_abs_diff": 0.0, "num_diff": 0, "nonfinite_diff": 0})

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


class SyntheticWavTests(unittest.TestCase):
    """stats/compare/tone over hand-built WAV files, no plugin involved."""

    def setUp(self) -> None:
        self._scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self._scratch.cleanup)

    def write(self, name: str, data: bytes) -> Path:
        path = Path(self._scratch.name) / name
        path.write_bytes(data)
        return path

    def test_valid_float32_wav_stats(self):
        samples = f32(0.0, 0.0, 0.25, -0.5, 0.75, 0.0)
        path = self.write("valid.wav", wav_bytes(samples))
        s = h.stats(path)
        self.assertEqual(set(s), {"frames", "peak", "rms", "first_nonzero", "nonfinite"})
        self.assertEqual(s["frames"], 3)
        self.assertAlmostEqual(s["peak"], 0.75)
        self.assertAlmostEqual(s["rms"], math.sqrt((0.25 ** 2 + 0.5 ** 2 + 0.75 ** 2) / 6.0))
        self.assertEqual(s["first_nonzero"], 1)
        self.assertEqual(s["nonfinite"], 0)
        self.assertEqual(h.compare(path, path),
                         {"max_abs_diff": 0.0, "num_diff": 0, "nonfinite_diff": 0})

    def test_valid_extensible_wav_is_accepted(self):
        samples = f32(0.25, 0.25, -0.25, -0.25)
        extensible = fmt_payload(format_tag=0xFFFE, extensible=True, rate=48000)
        ext_path = self.write("extensible.wav", wav_bytes(samples, fmt=extensible))
        plain_path = self.write("plain.wav", wav_bytes(samples))
        s = h.stats(ext_path)
        self.assertEqual(s["frames"], 2)
        self.assertAlmostEqual(s["peak"], 0.25)
        self.assertEqual(s["nonfinite"], 0)
        # WAVEFORMATEXTENSIBLE with zero valid bits also means all 32 bits.
        zero_bits = fmt_payload(format_tag=0xFFFE, extensible=True, valid_bits=0)
        zero_path = self.write("extensible-zero-bits.wav", wav_bytes(samples, fmt=zero_bits))
        self.assertEqual(h.compare(zero_path, plain_path),
                         {"max_abs_diff": 0.0, "num_diff": 0, "nonfinite_diff": 0})

    def test_unknown_chunks_and_odd_padding_are_skipped(self):
        samples = f32(1.0, 0.0)
        path = self.write("chunks.wav",
                          wav_bytes(samples, extra=[(b"JUNK", b"abc"), (b"LIST", b"xy")]))
        s = h.stats(path)
        self.assertEqual(s["frames"], 1)
        self.assertEqual(s["first_nonzero"], 0)
        self.assertEqual(s["nonfinite"], 0)

    def test_compare_separates_nonfinite_differences(self):
        # Index 0/1 same, 2 finite diff 0.5, 3 same, 4 NaN vs finite, 5 same,
        # 6 +Inf vs +Inf (same bits -> not a diff), 7 -Inf vs +Inf, 8 identical NaN
        # bits, 9 same, 10 -0.0 vs 0.0 (different bits, zero magnitude), 11 same,
        # 12 NaN with a different payload, 13 same.
        a = f32(0x3F800000, 0x00000000, 0x40000000, 0x40400000, 0x7FC00000, 0x40A00000,
                0x7F800000, 0xFF800000, 0x7FC00000, 0x40E00000, 0x80000000, 0x41100000,
                0x7FC00001, 0x41300000)
        b = f32(0x3F800000, 0x00000000, 0x40200000, 0x40400000, 0x40800000, 0x40A00000,
                0x7F800000, 0x7F800000, 0x7FC00000, 0x40E00000, 0x00000000, 0x41100000,
                0x7FC00002, 0x41300000)
        path_a = self.write("a.wav", wav_bytes(a))
        path_b = self.write("b.wav", wav_bytes(b))
        output = h.run("compare", str(path_a), str(path_b))
        self.assertEqual(json.loads(output),
                         {"max_abs_diff": 0.5, "num_diff": 5, "nonfinite_diff": 3})
        self.assertNotIn("nan", output.lower())
        self.assertNotIn("inf", output.lower())

    def test_stats_and_tone_on_nonfinite_samples_stay_valid_json(self):
        # 0.0, 0.0, NaN, +Inf, -Inf, 2.0 -> 3 frames; peak/rms only see finite values.
        data = f32(0x00000000, 0x00000000, 0x7FC00000, 0x7F800000, 0xFF800000, 0x40000000)
        path = self.write("nonfinite.wav", wav_bytes(data))
        output = h.run("stats", str(path))
        s = json.loads(output)
        self.assertEqual(set(s), {"frames", "peak", "rms", "first_nonzero", "nonfinite"})
        self.assertEqual(s["frames"], 3)
        self.assertAlmostEqual(s["peak"], 2.0)
        self.assertAlmostEqual(s["rms"], math.sqrt(4.0 / 6.0))
        self.assertEqual(s["first_nonzero"], -1)
        self.assertEqual(s["nonfinite"], 3)
        self.assertNotIn("nan", output.lower())
        self.assertNotIn("inf", output.lower())
        tone_output = h.run("tone", str(path), "--freq", "1000")
        amplitude = json.loads(tone_output)["amplitude"]
        self.assertTrue(math.isfinite(amplitude))
        self.assertNotIn("nan", tone_output.lower())
        self.assertNotIn("inf", tone_output.lower())

    def test_malformed_wavs_are_rejected(self):
        data = f32(0.0, 0.0, 1.0, 0.5)
        valid = wav_bytes(data)

        def patched(offset: int, replacement: bytes) -> bytes:
            mutated = bytearray(valid)
            mutated[offset:offset + len(replacement)] = replacement
            return bytes(mutated)

        data_at = valid.index(b"data", 12)
        incomplete = bytearray(valid + b"xyz")
        incomplete[4:8] = struct.pack("<I", len(incomplete) - 8)
        no_pad_body = (chunk(b"fmt ", fmt_payload()) + chunk(b"data", data) +
                       b"JUNK" + struct.pack("<I", 1) + b"x")
        no_pad = b"RIFF" + struct.pack("<I", 4 + len(no_pad_body)) + b"WAVE" + no_pad_body
        pcm_guid = bytes.fromhex("0100000000001000800000aa00389b71")

        cases = {
            "wrong RIFF id": (b"RIFX" + valid[4:], "not a RIFF"),
            "wrong WAVE id": (valid[:8] + b"WAVX" + valid[12:], "not a WAVE"),
            "empty file": (b"", "not a RIFF"),
            "short header": (valid[:10], "truncated"),
            "declared RIFF size exceeds file": (
                patched(4, struct.pack("<I", len(valid))), "declared RIFF size exceeds"),
            "declared RIFF size too small": (
                patched(4, struct.pack("<I", 2)), "RIFF size is too small"),
            "declared RIFF size cuts off fmt": (
                patched(4, struct.pack("<I", 20)), "exceeds the declared RIFF size"),
            "incomplete chunk header": (bytes(incomplete), "incomplete chunk header"),
            "data chunk exceeds declared RIFF": (
                patched(data_at + 4, struct.pack("<I", 24)), "exceeds the declared RIFF size"),
            "odd trailing chunk without pad": (no_pad, "padding extends past the declared RIFF"),
            "fmt chunk too small": (
                wav_bytes(data, fmt=fmt_payload()[:14]), "fmt chunk is too small"),
            "PCM format tag": (
                wav_bytes(data, fmt=fmt_payload(format_tag=1)), "format tag 1"),
            "mono channels": (
                wav_bytes(data, fmt=fmt_payload(channels=1)), "channels: 1"),
            "16-bit samples": (
                wav_bytes(data, fmt=fmt_payload(bits=16)), "bits per sample: 16"),
            "block align mismatch": (
                wav_bytes(data, fmt=fmt_payload(block_align=4)), "block align 4"),
            "zero sample rate": (
                wav_bytes(data, fmt=fmt_payload(rate=0)), "sample rate 0"),
            "sample rate overflows int32": (
                wav_bytes(data, fmt=fmt_payload(rate=0x80000000, byte_rate=0)),
                "sample rate 2147483648"),
            "byte rate mismatch": (
                wav_bytes(data, fmt=fmt_payload(byte_rate=12345)), "byte rate 12345"),
            "extensible truncated": (
                wav_bytes(data, fmt=fmt_payload(format_tag=0xFFFE, extensible=True)[:30]),
                "extensible fmt chunk is too small"),
            "extensible extension too small": (
                wav_bytes(data,
                          fmt=fmt_payload(format_tag=0xFFFE, extensible=True, extension_size=21)),
                "bad extensible fmt extension size"),
            "extensible extension overruns chunk": (
                wav_bytes(data,
                          fmt=fmt_payload(format_tag=0xFFFE, extensible=True, extension_size=24)),
                "bad extensible fmt extension size"),
            "extensible wrong GUID": (
                wav_bytes(data,
                          fmt=fmt_payload(format_tag=0xFFFE, extensible=True, subformat=pcm_guid)),
                "SubFormat GUID"),
            "extensible valid bits 24": (
                wav_bytes(data,
                          fmt=fmt_payload(format_tag=0xFFFE, extensible=True, valid_bits=24)),
                "extensible valid bits: 24"),
            "data not a multiple of frame bytes": (
                wav_bytes(f32(1.0)), "not a multiple of the 8-byte frame"),
            "duplicate fmt chunk": (
                riff(chunk(b"fmt ", fmt_payload()) + chunk(b"fmt ", fmt_payload()) +
                     chunk(b"data", data)),
                "duplicate fmt chunk"),
            "duplicate data chunk": (
                riff(chunk(b"fmt ", fmt_payload()) + chunk(b"data", data) +
                     chunk(b"data", data)),
                "duplicate data chunk"),
        }
        for name, (raw, expected) in cases.items():
            with self.subTest(case=name):
                path = self.write("malformed.wav", raw)
                with self.assertRaises(h.HarnessError) as ctx:
                    h.run("stats", str(path))
                self.assertIn(expected, str(ctx.exception))
                # compare goes through the same reader and rejects it too.
                with self.assertRaises(h.HarnessError):
                    h.compare(self.write("valid.wav", valid), path)


class CliValidationTests(unittest.TestCase):
    """Bad numeric flags fail before the plugin bundle is ever opened."""

    def setUp(self) -> None:
        self._scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self._scratch.cleanup)
        self.root = Path(self._scratch.name)
        self.missing_bundle = str(self.root / "no-such-bundle.vst3")
        self.out = self.root / "out.wav"

    def assertRejectedBeforeLoad(self, flags, *expected):
        with self.assertRaises(h.HarnessError) as ctx:
            h.run("render", self.missing_bundle, "--out", str(self.out), *flags)
        message = str(ctx.exception)
        self.assertNotIn("cannot load bundle", message)
        for needle in expected:
            self.assertIn(needle, message)
        self.assertFalse(self.out.exists(), "a rejected render must not write output")

    def test_invalid_render_flags_are_rejected_before_plugin_load(self):
        cases = [
            (("--seconds", "0"), ("--seconds", "positive")),
            (("--seconds", "-0.0"), ("--seconds", "positive")),
            (("--seconds", "-1"), ("--seconds", "positive")),
            (("--seconds", "nan"), ("--seconds", "finite")),
            (("--seconds", "inf"), ("--seconds", "finite")),
            (("--seconds", "-inf"), ("--seconds", "finite")),
            (("--seconds", "1e309"), ("--seconds", "finite")),
            (("--seconds", "1e-9", "--rate", "1"), ("too short",)),
            (("--seconds", "1e300", "--rate", "48000"), ("too long",)),
            (("--seconds", "1e15", "--rate", "48000"), ("too long",)),
            (("--rate", "0"), ("--rate", "positive")),
            (("--rate", "-48000"), ("--rate", "positive")),
            (("--rate", "48000.5"), ("--rate", "whole")),
            (("--rate", "2147483648"), ("--rate", "2147483647")),
            (("--rate", "nan"), ("--rate", "finite")),
            (("--rate", "inf"), ("--rate", "finite")),
            (("--block", "0"), ("--block", "65536")),
            (("--block", "-1"), ("--block", "65536")),
            (("--block", "65537"), ("--block", "65536")),
            (("--block", "64.5"), ("--block", "65536")),
            (("--block", "1e20"), ("--block", "65536")),
            (("--block", "nan"), ("--block", "finite")),
            (("--block", "inf"), ("--block", "finite")),
            (("--norm", "osc/pitch=nan"), ("--norm", "finite")),
            (("--norm", "osc/pitch=inf"), ("--norm", "finite")),
            (("--norm", "osc/pitch=-inf"), ("--norm", "finite")),
            (("--plain", "osc/index=nan"), ("--plain", "finite")),
            (("--norm", "osc/pitch=0.5@nan"), ("@seconds", "finite")),
            (("--norm", "osc/pitch=0.5@inf"), ("@seconds", "finite")),
            (("--note", "nan:0.8"), ("--note pitch", "finite")),
            (("--note", "inf:0.8"), ("--note pitch", "finite")),
            (("--note", "128:0.8"), ("--note pitch", "MIDI")),
            (("--note", "-1:0.8"), ("--note pitch", "MIDI")),
            (("--note", "60.5:0.8"), ("--note pitch", "MIDI")),
            (("--note", "60:nan"), ("--note velocity", "finite")),
            (("--note", "60:inf"), ("--note velocity", "finite")),
            (("--note", "60:1e300"), ("--note velocity", "float")),
        ]
        for flags, expected in cases:
            with self.subTest(flags=flags):
                self.assertRejectedBeforeLoad(flags, *expected)

    def test_boundary_values_pass_validation_and_reach_the_plugin_loader(self):
        cases = [
            ("--seconds", "0.001"),
            ("--rate", "2147483647"),
            ("--block", "1"),
            ("--block", "65536"),
            ("--note", "0:0.8"),
            ("--note", "127:0.8"),
            ("--norm", "osc/pitch=0.5@1"),
        ]
        for flags in cases:
            with self.subTest(flags=flags):
                with self.assertRaises(h.HarnessError) as ctx:
                    h.run("render", self.missing_bundle, "--out", str(self.out), *flags)
                self.assertIn("cannot load bundle", str(ctx.exception))

    def test_tone_rejects_nonfinite_freq_before_reading_the_wav(self):
        for value in ("nan", "inf", "-inf", "1e309"):
            with self.subTest(value=value):
                with self.assertRaises(h.HarnessError) as ctx:
                    h.run("tone", str(self.root / "missing.wav"), "--freq", value)
                message = str(ctx.exception)
                self.assertIn("--freq", message)
                self.assertIn("not a finite number", message)
                self.assertNotIn("cannot read", message)


if __name__ == "__main__":
    unittest.main()
