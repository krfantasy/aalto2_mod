#pragma once

// Facts measured by the oscillator probe (Task 7), to be pinned here for the FM /
// AM / timbre routes of the later tasks.
//
// STATUS: NOT FILLED — the probe's analysis (tools/analyze_probe.py) exits 3 on
// the plan's amended assertions, because the measurement contradicts the plan's
// static expectations in three ways (docs/probe-results.md has the full record):
//
// 1. The timbre control does not arrive on in4. At settled calls exactly one of
//    in1..in6 follows the osc/timbre knob, and it is in2.
// 2. in2 carries the raw knob value, not 1/(a + b*u + 1): t = 0, 0.5, 1.0 for
//    knob positions 0, 0.5, 1.0 (settled, constant within a call). The plan's
//    t0 ~= 1 with a ~= 0 and b ~= 125 is not what the oscillator receives, so
//    kTimbreRecipA and kTimbreRecipB have no measured values; the reciprocal
//    mapping, if it exists, happens inside the core, not before it.
// 3. The plan's call geometry was off by the internal oversampling: the
//    oscillator runs 4x per 64-frame host block (one call = 64 internal samples
//    = 16 host frames), the discarded warm-up block runs its calls too, and each
//    processCore call rewrites only half of the 64-float buffer (the step probe
//    shows [0:32] and [32:64] carrying different values while a knob ramps).
//
// What the measurement DID confirm: the parameter store holds real units
// (osc/index reads 11.0 at norm 1 and 5.5 at norm 0.5), and voice/core reads
// agree per call.
//
// The constants below are named for when the controller rules on the evidence;
// they are deliberately absent so that nothing guessed can be compiled in:
//
//   inline constexpr int kTimbreArgNo   = ?;  // measured candidate: 2 (in2), raw knob units
//   inline constexpr float kTimbreRecipA = ?; // no measured value
//   inline constexpr float kTimbreRecipB = ?; // no measured value
