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

// The smoother of the AM and the timbre routes is the plugin's own ml::Vactrol, used
// as AaltoOscillator uses the two it keeps: one for its index row, which reaches the
// core as in7, and one for its timbre row, which reaches it as in2 (dsp.hpp has the
// layout, aalto_build.hpp the two functions, and
// docs/research/aalto-2.0.3-arm64.md, "ml::Vactrol", the use). The Aalto manual
// documents the design ("it slews up much faster than down, and has a complex
// nonlinear decay"); the Buchla 259 it descends from drives its modulation indices
// through VTL5C3/2 vactrols.
//
// The plugin's vactrol steps once per host sample: the oscillator is called once per
// voice block with 64 host samples to a row, and runs each of its two over that row,
// tuned for the host rate. A route steps its copy once per core sample,
// kCoreCallsPerVoiceBlock times per host sample. So the copy is tuned for the core
// rate, one over the host rate divided by that count, and moves as far in a voice block
// as the plugin's own does: the same curve in time, to within three parts in a thousand
// while it rises and four in ten thousand while it falls. Measured on the plugin's own,
// through the FM gate, which hands the oscillator its index row zeroed: at the end of
// the first core call after the switch its vactrol stands at 0.9381 of where it stood,
// at the end of the second at 0.8800 and of the fourth at 0.7745, and a route's at
// 0.9381, 0.8801 and 0.7746 (dsp_tests.cpp).

} // namespace aalto2mod
