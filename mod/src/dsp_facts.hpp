#pragma once

// Facts measured by the oscillator probe (Task 7 of the plan). The numbers are in
// docs/probe-results.md; tools/analyze_probe.py re-derives them from the dumps and
// exits non-zero when a scenario stops matching.

namespace aalto2mod {

// The timbre control arrives on in2. In processCore, in2 is copied to x22 at
// 0x176560 and consumed through x22 from 0x176aa8 on; x2 is never read again, so
// at the core-timbre site (0x17674c) a route works through x22, never x2.
inline constexpr int kTimbreArgNo = 2;      // in2, reached through x22 at the core-timbre site
inline constexpr float kTimbreArgMin = 0.f; // the argument is the timbre knob position itself
inline constexpr float kTimbreArgMax = 1.f;

// The oscillator's input rows are in real knob units, and index and timbre are one
// row further than the handoff document had them before it was corrected.
inline constexpr int kRowIndex = 3;  // row3: the index knob (measured 11.0 / 5.5)
inline constexpr int kRowTimbre = 4; // row4: the timbre knob (measured 1.0)

// The parameter store holds real units too (osc/index reads 11.0 / 5.5).
inline constexpr float kIndexFullScale = 11.f;

// Four voices are processed per 64-frame host block, and each voice's oscillator
// calls processCore twice, 64 core samples each: eight calls per host block.
inline constexpr int kCoreCallsPerVoiceBlock =
    2; // 96,000 core samples per second per voice at 48 kHz
// Aalto smooths its oscillator's depth-control inputs with a vactrol-style one-pole:
// fast attack, slow release. Measured in the pristine binary by the FM-gate step
// probe: the deviation input decays by a factor of 0.880 per 64-sample row after a
// step — a release rate of 0.002 per sample at the 48,000 Hz voice rate, tau about
// 10.4 ms — and the constant pair {0.002, 0.0016} sits at 0x2d02e0 in processVoice's
// literal pool. The Aalto manual documents the same design ("it slews up much faster
// than down"), and the Buchla 259 it descends from drives its modulation indices
// through VTL5C3/2 vactrols (turn-on 3 ms, turn-off up to 50 ms). The mod's smoother
// keeps that shape, one rate per direction, stated per core sample at 96,000 per
// second:
//
//   attack  0.0035 (tau 288 core samples, about 3.0 ms — the VTL5C3/2's turn-on time
//                   to 63 %; the vendor's own attack is faster, and this one keeps the
//                   timbre route's onset as gentle as the part it is named after)
//   release 0.001  (the vendor's 0.002 rescaled from the voice rate to the core rate;
//                   tau 1000 core samples, about 10.4 ms)
inline constexpr float kAttackPerSample = 0.0035f;
inline constexpr float kReleasePerSample = 0.001f;

} // namespace aalto2mod
