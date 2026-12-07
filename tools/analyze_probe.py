"""Analyzes the oscillator probe dumps and records the measured DSP facts.

Reads the scenario directories under --probe-root (written by probe_oscillator.py;
the static scenarios dump settled calls 589:604, timbre_step dumps calls 1:200 of
the in1..in6 buffers), prints a table (rows: row0..row7, in1..in9, carrier, mod;
columns: scenarios), writes --out, and asserts the facts mod/src/dsp_facts.hpp is
built on:

1. Exactly one of in1..in6 follows the timbre knob: it differs between base and
   timbre and between base and timbre_half, and it is identical (within
   tolerance) between base and each of shape, noise and offset. The script
   records which buffer it is (measured: in2).
2. That buffer's values at knob 0, 0.5 and 1.0 are 0, 0.5 and 1.0 within 1e-3.
3. In timbre_step, from the first call whose timbre buffer moves away from 0,
   every following dumped call's buffer differs from the previous call's in both
   halves [0:32] and [32:64], and the rise continues across each oscillator
   invocation's internal call boundary (the first sample of call n+1 is >= the
   last sample of call n). Both half-block buffers are redrawn on every call, so
   the buffer may be edited in place.
4. The index readings are 11.0 for index and 5.5 for index_half (within 1e-6),
   with the voice and the core helper in agreement.
5. Geometry, derived — never hard-coded — from every scenario's index_param.txt:
   8 processCore calls and 4 oscillator invocations per 64-frame host block, 2
   core calls per voice block, over a render of 151 host blocks. The pitch
   scenario adds that row5 and in1 of the sounding voice read note / 48000 at
   both notes: the default patch sounds an octave below concert pitch, so notes
   69 and 81 are 220 Hz and 440 Hz.
6. The input rows are in real knob units: row3 follows the index knob and row4
   the timbre knob.

The table reads the sounding voice. It is identified in a block as the voice dump
whose row5 mean is not the most common one in that block; the script prints which
voice it is. Where no voice is distinguishable, the script says so, and a cell is
shown only where every voice of the block dumps the same values — which are then
the sounding voice's as well, whichever it is.

Any failed assertion makes the script exit 3 after the results file is written.

Standard library only.
"""

import argparse
import struct
import sys
from dataclasses import dataclass, field
from pathlib import Path

# The standard scenario columns, in order.
SCENARIOS = ["base", "pitch", "ratio", "index", "index_half", "timbre",
             "timbre_half", "shape", "noise", "offset", "timbre_step"]

# The table rows, in order: the voice rows first, then the core buffers.
ROW_NAMES = [f"row{k}" for k in range(8)]
CORE_NAMES = [f"in{k}" for k in range(1, 10)] + ["carrier", "mod"]
TABLE_ROWS = ROW_NAMES + CORE_NAMES

IN_NAMES = ["in1", "in2", "in3", "in4", "in5", "in6"]

# Knob positions of the three timbre scenarios, and the scenarios that move one knob.
TIMBRE_KNOBS = [("base", 0.0), ("timbre_half", 0.5), ("timbre", 1.0)]
KNOB_SCENARIOS = ["pitch", "ratio", "index", "index_half", "timbre", "timbre_half",
                  "shape", "noise", "offset"]

KNOB_TOLERANCE = 1e-3
INDEX_TOLERANCE = 1e-6
IDENTITY_TOLERANCE = 1e-6  # relative: when two buffers "differ"
RATE_TOLERANCE = 1e-5

# The render probe_oscillator.py makes: RENDER_SECONDS of note at the harness's
# HOST_RATE, HOST_BLOCK frames per process() call, after one silent warm-up block
# that the harness discards. And the two notes the scenarios play.
HOST_RATE = 48000
HOST_BLOCK = 64
RENDER_SECONDS = 0.2
WARM_UP_BLOCKS = 1
HOST_BLOCKS = WARM_UP_BLOCKS + round(RENDER_SECONDS * HOST_RATE / HOST_BLOCK)  # 151
# The two notes the pitch scenarios play, at the frequencies the default patch sounds
# them: an octave below concert pitch (measured on the pristine plugin,
# tools/test_dsp.py).
NOTE_HZ = {"base": 220.0, "pitch": 440.0}  # notes 69 and 81


def f32(path: Path) -> list[float]:
    """The little-endian float32 values of a dump, or [] when the file is missing."""
    try:
        data = path.read_bytes()
    except FileNotFoundError:
        return []
    return list(struct.unpack(f"<{len(data) // 4}f", data))


def mean(values: list[float]) -> float | None:
    return sum(values) / len(values) if values else None


def differs(a: list[float], b: list[float]) -> bool:
    """True when two buffers hold different values, at a relative tolerance."""
    if len(a) != len(b) or not a:
        return False
    scale = max([1.0] + [abs(x) for x in a] + [abs(x) for x in b])
    return max(abs(x - y) for x, y in zip(a, b)) > IDENTITY_TOLERANCE * scale


def show(x: float | None) -> str:
    return "-" if x is None else f"{x:+.6g}"


@dataclass
class Probe:
    """One scenario directory of dumps."""

    dir: Path
    core_calls: set[int] = field(default_factory=set)
    voice_calls: set[int] = field(default_factory=set)

    def __post_init__(self) -> None:
        if self.dir.is_dir():
            for path in self.dir.glob("core_*_*.f32"):
                self.core_calls.add(int(path.name.split("_")[1]))
            for path in self.dir.glob("voice_*_*.f32"):
                self.voice_calls.add(int(path.name.split("_")[1]))

    def core(self, call: int, name: str) -> list[float]:
        return f32(self.dir / f"core_{call}_{name}.f32")

    def row(self, call: int, name: str) -> list[float]:
        return f32(self.dir / f"voice_{call}_{name}.f32")

    def last_core_call(self) -> int | None:
        return max(self.core_calls) if self.core_calls else None

    def core_buffers(self, call: int | None) -> dict[str, list[float]]:
        return {name: self.core(call, name) for name in CORE_NAMES} if call else {}

    def index(self) -> dict[str, dict[int, float]]:
        """The index_param.txt lines, {tag: {call number: value}}."""
        out: dict[str, dict[int, float]] = {}
        path = self.dir / "index_param.txt"
        if not path.exists():
            return out
        for line in path.read_text().splitlines():
            fields = line.split()
            if len(fields) != 3:
                continue
            tag, call, value = fields[0], int(fields[1]), float(fields[2])
            out.setdefault(tag, {})[call] = value
        return out


@dataclass
class Choice:
    """What one scenario's table column reads, and why."""

    call: int | None = None            # the core call the core cells read
    voice: int | None = None           # the voice the row cells come from, once identified
    rows: dict[str, list[float]] = field(default_factory=dict)
    core: dict[str, list[float]] = field(default_factory=dict)
    note: str = ""


def identify(probe: Probe, voices: list[int]) -> tuple[int | None, str]:
    """The voice in `voices` that sounds: the one whose row5 mean is not the most
    common one in the block. Returns (voice or None, why)."""
    means = {n: mean(probe.row(n, "row5")) for n in voices}
    if any(m is None for m in means.values()):
        return None, "a row5 dump of the block is missing"
    groups: list[list] = []  # [mean, [voices]]: means equal within tolerance are one group
    for n in sorted(means):
        for group in groups:
            if abs(group[0] - means[n]) <= IDENTITY_TOLERANCE * max(1.0, abs(group[0]), abs(means[n])):
                group[1].append(n)
                break
        else:
            groups.append([means[n], [n]])
    if len(groups) == 1:
        return None, f"all {len(voices)} voices read row5 = {groups[0][0]:.6g}"
    groups.sort(key=lambda group: (-len(group[1]), group[1][0]))
    minority = [n for group in groups[1:] for n in group[1]]
    if len(minority) == 1:
        return minority[0], (f"row5 = {means[minority[0]]:.6g} against {groups[0][0]:.6g} "
                             "for the other voices")
    return None, "the row5 means split " + "/".join(str(len(g[1])) for g in groups)


def choose(probe: Probe, calls_per_block: int, voices_per_block: int,
           calls_per_voice: int) -> Choice:
    """The last complete host block of voice dumps, and the voice it reads."""
    blocks: dict[int, list[int]] = {}
    for n in sorted(probe.voice_calls):
        blocks.setdefault((n - 1) // calls_per_block, []).append(n)
    complete = {b: v for b, v in blocks.items() if len(v) == voices_per_block}
    last = probe.last_core_call()
    if not complete:
        note = (f"no complete host block of voice dumps in its range; the core cells "
                f"are the last dumped call, {last}" if last is not None else "no dumps")
        return Choice(call=last, core=probe.core_buffers(last), note=note)

    block, voices = max(complete.items())
    where = f"host block {block} (counting from 0 at the discarded warm-up block)"
    last_calls = [n + calls_per_voice - 1 for n in voices]  # each voice's last core call
    voice, why = identify(probe, voices)
    if voice is not None:
        call = voice + calls_per_voice - 1
        return Choice(call=call, voice=voice,
                      rows={name: probe.row(voice, name) for name in ROW_NAMES},
                      core=probe.core_buffers(call),
                      note=f"sounding voice {voice} in {where} ({why})")

    # Not distinguishable: show a buffer only where every voice of the block dumps
    # the same values. Those are the sounding voice's too, whichever it is; anything
    # the voices disagree on is left empty rather than read from a resting voice.
    rows: dict[str, list[float]] = {}
    for name in ROW_NAMES:
        dumps = [probe.row(n, name) for n in voices]
        rows[name] = dumps[0] if dumps[0] and all(d == dumps[0] for d in dumps) else []
    core: dict[str, list[float]] = {}
    for name in CORE_NAMES:
        dumps = [probe.core(c, name) for c in last_calls]
        core[name] = dumps[0] if dumps[0] and all(d == dumps[0] for d in dumps) else []
    shared = all(rows.values()) and all(core.values())
    shown = ("every voice in the block dumps the same values, so the cells are the "
             "sounding voice's as well" if shared else
             "the cells are left empty where the voices of the block disagree")
    return Choice(call=last_calls[0], rows=rows, core=core,
                  note=f"no distinguishable sounding voice in {where}: {why}; {shown}")


def derive_geometry(probes: dict[str, Probe]) -> dict[str, tuple[int, int, tuple[int, ...] | None]]:
    """Per scenario, from index_param.txt: the core and voice line counts, and
    (core lines per host block, voice lines per host block, core calls per voice
    block) when the lines form that structure, else None."""
    out = {}
    for name, probe in probes.items():
        lines = probe.index()
        core = sorted(lines.get("core", {}))
        voice = sorted(lines.get("voice", {}))
        numbers = None
        if (core and voice and len(core) % HOST_BLOCKS == 0
                and len(voice) % HOST_BLOCKS == 0 and len(core) % len(voice) == 0):
            per_voice = len(core) // len(voice)
            # The core lines run 1..N and the voice lines sit exactly per_voice apart.
            if (core == list(range(1, len(core) + 1))
                    and voice == [1 + k * per_voice for k in range(len(voice))]):
                numbers = (len(core) // HOST_BLOCKS, len(voice) // HOST_BLOCKS, per_voice)
        out[name] = (len(core), len(voice), numbers)
    return out


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe-root", default="build/probe", type=Path)
    parser.add_argument("--out", default="docs/probe-results.md", type=Path)
    args = parser.parse_args()

    probes = {name: Probe(args.probe_root / name) for name in SCENARIOS}

    # ---- Geometry, derived from index_param.txt -----------------------------------------

    geometry = derive_geometry(probes)
    numbers = {entry[2] for entry in geometry.values()}
    expected = {(8, 4, 2)}
    # The block structure the columns are read with: the derived one, or the expected
    # one when the lines do not form it (assertion 5 then fails and says so).
    calls_per_block, voices_per_block, calls_per_voice = 8, 4, 2
    if len(numbers) == 1 and None not in numbers:
        calls_per_block, voices_per_block, calls_per_voice = next(iter(numbers))

    # ---- What each table column reads ----------------------------------------------------

    choices = {name: choose(probe, calls_per_block, voices_per_block, calls_per_voice)
               for name, probe in probes.items()}

    def settled(name: str, buffer: str) -> list[float]:
        return choices[name].core.get(buffer, [])

    table = ["| buffer | " + " | ".join(SCENARIOS) + " |",
             "|---" * (len(SCENARIOS) + 1) + "|"]
    for name in TABLE_ROWS:
        cells = []
        for scenario in SCENARIOS:
            choice = choices[scenario]
            values = (choice.rows.get(name, []) if name in ROW_NAMES
                      else choice.core.get(name, []))
            cells.append(show(mean(values)))
        table.append(f"| {name} | " + " | ".join(cells) + " |")

    outcomes: list[str] = []
    facts: list[str] = []

    # ---- Assertion 1: which in-buffer carries the timbre knob ---------------------------

    timbre_name = None
    knob_values: list[tuple[str, float]] = []
    call = choices["base"].call
    if call is None:
        outcomes.append("FAIL 1: no core dumps under base; nothing to compare.")
    else:
        moving = [n for n in IN_NAMES if differs(settled("base", n), settled("timbre", n))]
        ident = [n for n in IN_NAMES if differs(settled("base", n), settled("timbre_half", n))]
        steady = [n for n in IN_NAMES
                  if not any(differs(settled("base", n), settled(s, n))
                             for s in ("shape", "noise", "offset"))]
        candidates = [n for n in moving if n in ident and n in steady]
        if len(moving) == 1 and candidates == moving:
            timbre_name = moving[0]
            outcomes.append(
                f"PASS 1: exactly one in-buffer follows the timbre knob at the settled "
                f"call {call}: {timbre_name} — it differs between base and timbre and "
                "between base and timbre_half, and is identical between base and each of "
                "shape, noise and offset.")
        else:
            outcomes.append(
                f"FAIL 1: at the settled call {call}, the in-buffers that differ between "
                f"base and timbre are {moving or 'none'}, the ones that also differ for "
                f"timbre_half are {ident or 'none'}, and those identical under "
                f"shape/noise/offset are {len(steady)} of six. "
                + ("No single buffer can be identified as the timbre argument."
                   if not candidates else f"Candidate: {candidates[0]}, but {len(moving)} move."))

    # ---- Assertion 2: the buffer's values at knob 0, 0.5, 1.0 ---------------------------

    if timbre_name is None:
        outcomes.append("FAIL 2: no timbre argument identified, so the knob-value check "
                        "cannot run.")
    else:
        ok = True
        for name, knob in TIMBRE_KNOBS:
            value = mean(settled(name, timbre_name))
            if value is None or abs(value - knob) > KNOB_TOLERANCE:
                ok = False
            knob_values.append((name, knob, value if value is not None else float("nan")))
        shown = ", ".join(f"knob {k} -> {v:.9g}" for _, k, v in knob_values)
        if ok:
            outcomes.append(
                f"PASS 2: {timbre_name} carries the timbre knob position itself: {shown} — "
                f"all within {KNOB_TOLERANCE} of their knob. There is no reciprocal mapping "
                "before the core.")
            facts.append(
                f"- The timbre control arrives on **{timbre_name}** as the raw knob position "
                f"(0..1): {shown}. No reciprocal mapping before the core; the plan's "
                "kTimbreRecipA/kTimbreRecipB are dropped.")
        else:
            outcomes.append(f"FAIL 2: {timbre_name} reads {shown}, not within "
                            f"{KNOB_TOLERANCE} of the knob positions 0, 0.5 and 1.0.")

    # ---- Assertion 3: the step redraw test ------------------------------------------------
    #
    # Each oscillator invocation calls processCore twice, once per half-block of the
    # host block. So odd call -> even call is inside one invocation (its first
    # half-block, then its second), and even -> next odd is the next voice starting
    # its first half-block over — on identical input rows, which is why the row then
    # repeats. The redraw is checked on every consecutive pair; the rise is checked
    # where a buffer continues the previous ramp, across the internal boundary.

    step = probes["timbre_step"]
    if timbre_name is None:
        outcomes.append("FAIL 3: no timbre argument identified, so the step redraw test "
                        "cannot run.")
    elif not step.core_calls:
        outcomes.append("FAIL 3: no timbre_step dumps.")
    else:
        calls = sorted(step.core_calls)
        buffers = {n: step.core(n, timbre_name) for n in calls}
        first = next((n for n in calls if max(abs(x) for x in buffers[n]) > IDENTITY_TOLERANCE),
                     None)
        if first is None:
            outcomes.append(f"FAIL 3: no call in the dumped range ({calls[0]}..{calls[-1]}) "
                            "moves away from 0.")
        else:
            redrawn = rising = True
            problem = None
            start = calls.index(first)
            for prev, n in zip(calls[start:-1], calls[start + 1:]):
                a, b = buffers[prev], buffers[n]
                if (max(abs(x - y) for x, y in zip(a[:32], b[:32])) <= 1e-9
                        or max(abs(x - y) for x, y in zip(a[32:], b[32:])) <= 1e-9):
                    redrawn = False
                    problem = f"call {n} does not differ from call {prev} in both halves"
                    break
                if prev % 2 == 1 and not b[0] >= a[63]:
                    rising = False
                    problem = (f"call {n} first sample {b[0]:.9g} is below call {prev} last "
                               f"sample {a[63]:.9g}")
                    break
            if redrawn and rising:
                outcomes.append(
                    f"PASS 3: {timbre_name} first moves away from 0 at call {first}; every "
                    f"following dumped call up to {calls[-1]} differs from its predecessor in "
                    "both halves [0:32] and [32:64] — the buffer is redrawn in full on every "
                    "call — and the rise continues across each invocation's internal call "
                    "boundary (first sample of call n+1 >= last sample of call n for every "
                    "odd n). The buffer may be edited in place.")
                facts.append(
                    "- The step probe shows both half-block buffers **redrawn in full on every "
                    "call**: consecutive calls differ in both halves, and the rise continues "
                    "across each invocation's internal call boundary (first half-block, then "
                    "second). The even -> next odd boundary repeats the row because the next "
                    "voice starts its first half-block on identical input rows. In-place "
                    "editing is safe.")
            else:
                outcomes.append(f"FAIL 3: {timbre_name} first moves at call {first}, but {problem}.")

    # ---- Assertion 4: the index readings --------------------------------------------------

    index_readings: dict[str, float | None] = {}
    a4_failures = []
    for name in SCENARIOS:
        tags = probes[name].index()
        if not tags:
            a4_failures.append(f"{name}: no index_param.txt lines")
            continue
        voice, core = tags.get("voice", {}), tags.get("core", {})
        mismatched = [n for n, v in voice.items() if n in core and core[n] != v]
        if mismatched:
            a4_failures.append(f"{name}: voice/core readings disagree at calls "
                               f"{sorted(mismatched)[:5]}")
        core_calls = sorted(core)
        if core_calls:
            index_readings[name] = core[core_calls[-1]]
    settled_index = index_readings.get("index")
    settled_half = index_readings.get("index_half")
    exact = (settled_index is not None and settled_half is not None
             and abs(settled_index - 11.0) <= INDEX_TOLERANCE
             and abs(settled_half - 5.5) <= INDEX_TOLERANCE)
    if a4_failures or not exact:
        detail = "; ".join(a4_failures) or (
            f"the readings index={settled_index}, index_half={settled_half} are not 11.0 "
            f"and 5.5 within {INDEX_TOLERANCE}")
        outcomes.append(f"FAIL 4: {detail}.")
    else:
        outcomes.append(
            f"PASS 4: voice and core readings agree on every line; the index readings are "
            f"{settled_index:.9g} and {settled_half:.9g} (within {INDEX_TOLERANCE} of 11.0 "
            "and 5.5). The parameter store holds real units.")
        facts.append(
            "- The parameter store holds **real units**: osc/index reads "
            f"{settled_index:.9g} at norm 1 and {settled_half:.9g} at norm 0.5, and the "
            "voice and the core helper read the same value on every line.")

    # ---- Assertion 5: geometry, derived ---------------------------------------------------

    core_lines, voice_lines, _ = geometry["base"]
    if numbers == expected:
        samples = len(settled("base", "in1"))  # one processCore call writes this many samples
        rate = calls_per_voice * samples * HOST_RATE / HOST_BLOCK
        pitch, base = choices["pitch"], choices["base"]
        notes = (("pitch", pitch, NOTE_HZ["pitch"]), ("base", base, NOTE_HZ["base"]))
        # The sounding voice's increments: row5 of its input rows and in1 of its core call.
        # Each is the note's frequency over the host rate: so much phase per host sample.
        row5 = {name: mean(choice.rows.get("row5", [])) for name, choice, _ in notes}
        in1 = {name: mean(choice.core.get("in1", [])) for name, choice, _ in notes}
        over_rate: list[float] = []
        if pitch.voice is not None and all(row5.values()) and all(in1.values()):
            for name, _, hz in notes:
                over_rate += [hz / row5[name], hz / in1[name]]
        if over_rate and all(abs(r - HOST_RATE) <= RATE_TOLERANCE * HOST_RATE for r in over_rate):
            outcomes.append(
                f"PASS 5: geometry derived from index_param.txt: {core_lines} core lines and "
                f"{voice_lines} voice lines per render over {HOST_BLOCKS} host blocks = "
                f"{calls_per_block} processCore calls and {voices_per_block} oscillator "
                f"invocations per {HOST_BLOCK}-frame host block, {calls_per_voice} core calls "
                f"per voice block; the core sample rate is {rate:.0f} per second per voice "
                f"({calls_per_voice} x {samples} x {HOST_RATE} / {HOST_BLOCK}), and row5 and "
                f"in1 of the sounding voice read note / {HOST_RATE} at both notes "
                f"({row5['pitch']:.9g} at {NOTE_HZ['pitch']:.0f} Hz, {row5['base']:.9g} at "
                f"{NOTE_HZ['base']:.0f} Hz).")
            facts.append(
                f"- Geometry (derived from index_param.txt): **{calls_per_block} processCore "
                f"calls and {voices_per_block} oscillator invocations per {HOST_BLOCK}-frame host "
                f"block**, {calls_per_voice} core calls of {samples} samples per voice block — "
                f"{core_lines} core lines and {voice_lines} voice lines over {HOST_BLOCKS} host "
                f"blocks (one warm-up, {HOST_BLOCKS - 1} note blocks). Core sample rate "
                f"**{rate:.0f} per second per voice**. On the pitch scenario, row5 and in1 of the "
                f"sounding voice read note / {HOST_RATE} at both notes, {NOTE_HZ['base']:.0f} Hz "
                f"and {NOTE_HZ['pitch']:.0f} Hz. The earlier record of 4 calls per host block and "
                "192,000 samples per second counted voice lines as core calls.")
        else:
            shown = ", ".join(f"{name}: row5 {show(row5[name])}, in1 {show(in1[name])}"
                              for name, _, _ in notes)
            outcomes.append(
                f"FAIL 5: the counts are 8 / 4 / 2, but row5 and in1 do not read note / "
                f"{HOST_RATE} at both notes ({shown}); the pitch scenario's sounding voice "
                "is identified" if pitch.voice is not None else
                f"FAIL 5: the counts are 8 / 4 / 2, but the pitch scenario has no identifiable "
                "sounding voice, so the pitch increments cannot be checked.")
    else:
        found = ", ".join(f"{name}: {entry[2]}" for name, entry in geometry.items())
        outcomes.append(f"FAIL 5: geometry derived from index_param.txt is not 8 / 4 / 2 "
                        f"in every scenario: {found}")

    # ---- Assertion 6: the input rows are in real knob units ------------------------------

    def rows_following(name: str) -> list[str] | None:
        base_rows, rows = choices["base"].rows, choices[name].rows
        if not all(base_rows.get(r) and rows.get(r) for r in ROW_NAMES):
            return None
        return [r for r in ROW_NAMES if differs(base_rows[r], rows[r])]

    def described(rows: list[str] | None) -> str:
        if rows is None:
            return "not available"
        return ", ".join(rows) if rows else "no row"

    following = {name: rows_following(name) for name in KNOB_SCENARIOS}
    mapping = "; ".join(f"{name} -> {described(rows)}" for name, rows in following.items())
    if (following["index"] == ["row3"] == following["index_half"]
            and following["timbre"] == ["row4"] == following["timbre_half"]):
        def cell(scenario: str, row: str) -> float:
            value = mean(choices[scenario].rows.get(row, []))
            return value if value is not None else float("nan")

        outcomes.append(
            "PASS 6: the input rows are in real knob units — row3 follows the index knob and "
            f"row4 the timbre knob: {mapping}.")
        facts.append(
            "- The input rows are in **real knob units**: row3 is the index knob "
            f"({cell('index', 'row3'):.6g} / {cell('index_half', 'row3'):.6g} at norm 1 / 0.5) "
            f"and row4 the timbre knob ({cell('timbre', 'row4'):.6g} / "
            f"{cell('timbre_half', 'row4'):.6g}); row5 is the pitch increment. Rows that "
            f"follow each knob: {mapping}. The handoff document had index and timbre one row "
            "off.")
    else:
        outcomes.append("FAIL 6: the rows that follow the knobs are " + mapping
                        + ", not row3 for index and row4 for timbre.")

    # ---- The results file ----------------------------------------------------------------

    out = ["# Oscillator probe results (Task 7)", "",
           "The index readings at the top are each the reading of the last core call of "
           "the scenario's render, call 1208. The static scenarios dump buffers of settled "
           "calls 589:604; timbre_step dumps calls 1:200 of in1..in6 to follow the ramp.", ""]
    out += [f"- `{name}`: index reading {show(index_readings.get(name))}" for name in SCENARIOS]
    out += ["", "## Facts (measured)", ""] + facts
    out += ["", "## Which voice each column reads", ""]
    out += [f"- {name}: {choices[name].note}" for name in SCENARIOS]
    out += ["", "## Mean per buffer and scenario", "",
            "Cells are the mean of one dump: the input rows of the voice named above, and "
            "the core buffers of that voice's last call of its block (call "
            f"{choices['base'].call} for the static scenarios), or for timbre_step the last "
            f"dumped call ({choices['timbre_step'].call}). A dash marks a buffer that was not "
            "dumped or that the voices of the block disagree on.", ""]
    out += table
    out += ["", "## Assertions", ""] + [f"- {o}" for o in outcomes] + [""]

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text("\n".join(out))

    print("\n".join(out))
    failed = sum(1 for o in outcomes if o.startswith("FAIL"))
    print(f"\n{len(outcomes) - failed} passed, {failed} failed")
    return 3 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
