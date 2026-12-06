"""Analyzes the oscillator probe dumps and records the measured DSP facts.

Reads the scenario directories under --probe-root (written by probe_oscillator.py),
prints a table (rows: row0..row7, in1..in9, carrier, mod; columns: scenarios;
cells: mean of the last dumped call) and writes --out, then asserts:

1. Among in1..in6, exactly one buffer differs between base and timbre at the last
   call in range, the same one differs between base and timbre_half, and that
   buffer is identical between base and each of shape, noise and offset. Its three
   means are t0, t_half, t1.
2. With a = 1/t0 - 1 and b = 2*((1/t_half - 1) - a), (1/t1 - 1) - a is within
   5 % of b: the control would follow t = 1/(a + b*u + 1).
3. In timbre_step, within four calls after the first call whose buffer moves away
   from t0, both halves [0:32] and [32:64] show the final value.
4. In index_param.txt both helpers read the same value per call, and the settled
   index reading is twice the index_half reading. The absolute values are printed
   and recorded at the top of the results file: 11.0 and 5.5 would mean the store
   holds real units, 1.0 and 0.5 would mean normalized ones. Never fails on the
   absolute value.

Any failed assertion makes the script exit 3 after the results file is written:
the plan's rule is to stop and report, never to adjust a value to pass.

Standard library only.
"""

import argparse
import struct
import sys
from pathlib import Path

# The standard scenario columns, in order.
SCENARIOS = ["base", "pitch", "ratio", "index", "index_half", "timbre",
             "timbre_half", "shape", "noise", "offset", "timbre_step"]

# The table rows, in order: the voice rows first, then the core buffers.
ROW_NAMES = [f"row{k}" for k in range(8)]
CORE_NAMES = [f"in{k}" for k in range(1, 10)] + ["carrier", "mod"]
TABLE_ROWS = ROW_NAMES + CORE_NAMES

IN_NAMES = ["in1", "in2", "in3", "in4", "in5", "in6"]


def f32(path: Path) -> list[float]:
    """64 little-endian float32 values, or [] when the file does not exist."""
    try:
        data = path.read_bytes()
    except FileNotFoundError:
        return []
    return list(struct.unpack(f"<{len(data) // 4}f", data))


def index_lines(scenario_dir: Path) -> dict[str, dict[int, float]]:
    """The index_param.txt lines, {tag: {call number: value}}."""
    out: dict[str, dict[int, float]] = {}
    path = scenario_dir / "index_param.txt"
    if not path.exists():
        return out
    for line in path.read_text().splitlines():
        fields = line.split()
        if len(fields) != 3:
            continue
        tag, call, value = fields[0], int(fields[1]), float(fields[2])
        out.setdefault(tag, {})[call] = value
    return out


class Probe:
    """One scenario directory of dumps."""

    def __init__(self, directory: Path):
        self.dir = directory
        self.core_calls: set[int] = set()
        self.voice_calls: set[int] = set()
        if directory.is_dir():
            for path in directory.glob("core_*_*.f32"):
                self.core_calls.add(int(path.name.split("_")[1]))
            for path in directory.glob("voice_*_*.f32"):
                self.voice_calls.add(int(path.name.split("_")[1]))

    def core(self, call: int, name: str) -> list[float]:
        return f32(self.dir / f"core_{call}_{name}.f32")

    def row(self, call: int, name: str) -> list[float]:
        return f32(self.dir / f"voice_{call}_{name}.f32")

    def last_core_call(self) -> int | None:
        return max(self.core_calls) if self.core_calls else None

    def mean_cell(self, name: str) -> float | None:
        """Mean of the last dumped call for a table row, or None when missing."""
        if name in ROW_NAMES:
            calls = self.voice_calls
            read = self.row
        else:
            calls = self.core_calls
            read = self.core
        if not calls:
            return None
        values = read(max(calls), name)
        return sum(values) / len(values) if values else None


def differs(a: list[float], b: list[float]) -> bool:
    """True when two buffers hold different values, at a 1e-6 relative tolerance."""
    if len(a) != len(b) or not a:
        return False
    scale = max([1.0] + [abs(x) for x in a] + [abs(x) for x in b])
    return max(abs(x - y) for x, y in zip(a, b)) > 1e-6 * scale


def show(x: float | None) -> str:
    return "-" if x is None else f"{x:+.6g}"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--probe-root", default="build/probe", type=Path)
    parser.add_argument("--out", default="docs/probe-results.md", type=Path)
    args = parser.parse_args()

    probes = {name: Probe(args.probe_root / name) for name in SCENARIOS}

    # ---- The table -----------------------------------------------------------------------------

    lines: list[str] = []
    header = "| buffer | " + " | ".join(SCENARIOS) + " |"
    rule = "|---" * (len(SCENARIOS) + 1) + "|"
    lines += ["## Mean of the last dumped call, per buffer and scenario", "", header, rule]
    for name in TABLE_ROWS:
        cells = " | ".join(show(probes[s].mean_cell(name)) for s in SCENARIOS)
        lines.append(f"| {name} | {cells} |")

    # ---- Assertion 1: which in-buffer carries the timbre knob -----------------------------------

    outcomes: list[str] = []
    t0 = t_half = t1 = None
    timbre_name = None

    base = probes["base"]
    last = base.last_core_call()
    if last is None:
        outcomes.append("FAIL: no core dumps under base; nothing to compare.")
    else:
        timbre = probes["timbre"]
        half = probes["timbre_half"]
        moving = [n for n in IN_NAMES
                  if differs(base.core(last, n), timbre.core(last, n))]
        ident = [n for n in IN_NAMES
                 if differs(base.core(last, n), half.core(last, n))]
        same_as_base = [n for n in IN_NAMES
                        if not differs(base.core(last, n), probes["shape"].core(last, n))
                        and not differs(base.core(last, n), probes["noise"].core(last, n))
                        and not differs(base.core(last, n), probes["offset"].core(last, n))]
        candidates = [n for n in moving if n in ident and n in same_as_base]
        if len(moving) == 1 and candidates == moving:
            timbre_name = moving[0]
            t0 = sum(base.core(last, timbre_name)) / 64
            t_half = sum(half.core(last, timbre_name)) / 64
            t1 = sum(timbre.core(last, timbre_name)) / 64
            outcomes.append(
                f"PASS: exactly one in-buffer follows the timbre knob at call {last}: "
                f"{timbre_name} (t0={t0:.9g}, t_half={t_half:.9g}, t1={t1:.9g}); "
                "it is identical between base and shape/noise/offset.")
        else:
            outcomes.append(
                f"FAIL: at the last call in range ({last}), the in-buffers that differ "
                f"between base and timbre are {moving or 'none'}, the ones that also "
                f"differ for timbre_half are {ident or 'none'}, and those identical "
                f"under shape/noise/offset are {len(same_as_base)} of six "
                f"({', '.join(same_as_base) or 'none'}). "
                + ("No single buffer can be identified as the timbre argument."
                   if not candidates else
                   f"Candidate: {candidates[0]}, but {len(moving)} buffers move."))

    # ---- Assertion 2: the reciprocal mapping t = 1/(a + b*u + 1) --------------------------------

    if t0 is None:
        outcomes.append("FAIL: no timbre argument identified, so the reciprocal "
                        "mapping cannot be evaluated.")
    elif t0 == 0 or t_half == 0 or t1 == 0:
        outcomes.append(
            f"FAIL: the measured values t0={t0:.9g}, t_half={t_half:.9g}, "
            f"t1={t1:.9g} contain a zero, so 1/t - 1 is undefined: the measured "
            "control does not follow t = 1/(a + b*u + 1).")
    else:
        a = 1 / t0 - 1
        b = 2 * ((1 / t_half - 1) - a)
        residual = (1 / t1 - 1) - a
        if abs(residual - b) <= 0.05 * abs(b):
            outcomes.append(f"PASS: a={a:.9g}, b={b:.9g}, residual={residual:.9g} "
                            "is within 5 % of b.")
        else:
            outcomes.append(f"FAIL: a={a:.9g}, b={b:.9g}, but (1/t1 - 1) - a = "
                            f"{residual:.9g} is not within 5 % of b.")

    # ---- Assertion 3: the step rewrite test ------------------------------------------------------

    step = probes["timbre_step"]
    if timbre_name is None:
        outcomes.append("FAIL: no timbre argument identified, so the step rewrite "
                        "test cannot run.")
    elif not step.core_calls:
        outcomes.append("FAIL: no timbre_step dumps.")
    else:
        t_move = max(1e-9, 0.05 * abs((t1 or 0.0) - (t0 or 0.0)))
        means = {n: sum(step.core(n, timbre_name)) / 64 for n in sorted(step.core_calls)}
        first = next((n for n in sorted(means)
                      if abs(means[n] - (t0 or 0.0)) > t_move), None)
        if first is None:
            span = (min(step.core_calls), max(step.core_calls))
            outcomes.append(
                f"FAIL: no call in the dumped range {span} moves away from "
                f"t0={t0:.9g}; the knob step is never seen in the dumps.")
        else:
            target = 0.05 * abs((t1 or 0.0) - (t0 or 0.0)) + 1e-9
            within = None
            for m in range(first + 1, min(first + 5, max(step.core_calls) + 1)):
                values = step.core(m, timbre_name)
                if (abs(sum(values[:32]) / 32 - (t1 or 0.0)) <= target
                        and abs(sum(values[32:]) / 32 - (t1 or 0.0)) <= target):
                    within = m
                    break
            if within is not None:
                outcomes.append(f"PASS: {timbre_name} first moves at call {first}; "
                                f"both halves show the final value by call {within}.")
            else:
                halves = {m: (sum(step.core(m, timbre_name)[:32]) / 32,
                              sum(step.core(m, timbre_name)[32:]) / 32)
                          for m in range(first, min(first + 5, max(step.core_calls) + 1))}
                outcomes.append(
                    f"FAIL: {timbre_name} first moves at call {first}, but within "
                    f"four calls after it the halves never both show the final value "
                    f"t1={t1:.9g}: " + ", ".join(f"call {m}: ({lo:.6g}, {hi:.6g})"
                                                 for m, (lo, hi) in halves.items()))

    # ---- Assertion 4: the index readings --------------------------------------------------------

    index_readings: dict[str, float | None] = {}
    a4_failures: list[str] = []
    for name in SCENARIOS:
        tags = index_lines(args.probe_root / name)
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
    twice = (settled_index is not None and settled_half is not None
             and settled_half != 0
             and abs(settled_index - 2 * settled_half) <= 1e-6 * abs(settled_index))
    if a4_failures or not twice:
        detail = "; ".join(a4_failures) or (
            f"the index reading {settled_index} is not twice the index_half "
            f"reading {settled_half}")
        outcomes.append(f"FAIL: {detail}.")
    else:
        outcomes.append(f"PASS: voice and core readings agree per call; the settled "
                        f"index reading is {settled_index:.9g} and index_half reads "
                        f"{settled_half:.9g}, exactly half.")

    # ---- The results file -----------------------------------------------------------------------

    out = []
    out.append("# Oscillator probe results (Task 7)")
    out.append("")
    out.append("The absolute index readings at the last dumped call, at the top as "
               "the plan requires. 11.0 and 5.5 would mean the parameter store "
               "holds real units; 1.0 and 0.5 would mean normalized ones. The "
               "absolute value is never a failure.")
    out.append("")
    for name in SCENARIOS:
        reading = index_readings.get(name)
        out.append(f"- `{name}`: index reading {show(reading)}")
    out.append("")
    out += lines
    out.append("")
    out.append("## Assertions")
    out.append("")
    for o in outcomes:
        out.append(f"- {o}")
    out.append("")

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text("\n".join(out))

    print("\n".join(out))
    failed = sum(1 for o in outcomes if o.startswith("FAIL"))
    print(f"\n{len(outcomes) - failed} passed, {failed} failed")
    return 3 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
