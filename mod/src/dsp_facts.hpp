#pragma once

// Facts measured by the oscillator probe (Task 7 of the plan). The numbers are in
// docs/probe-results.md; tools/analyze_probe.py re-derives them from the dumps and
// exits non-zero when a scenario stops matching.

namespace aalto2mod {

// The timbre control arrives on in2. In processCore, in2 is copied to x22 at
// 0x176560 and consumed through x22 from 0x176aa8 on; x2 is never read again, so
// at the core-timbre site (0x17674c) a route works through x22, never x2.
inline constexpr int kTimbreArgNo = 2;       // in2, reached through x22 at the core-timbre site
inline constexpr float kTimbreArgMin = 0.f;  // the argument is the timbre knob position itself
inline constexpr float kTimbreArgMax = 1.f;

// The oscillator's input rows are in real knob units, and index and timbre are one
// row further than the handoff document had them before it was corrected.
inline constexpr int kRowIndex = 3;    // row3: the index knob (measured 11.0 / 5.5)
inline constexpr int kRowTimbre = 4;   // row4: the timbre knob (measured 1.0)

// The parameter store holds real units too (osc/index reads 11.0 / 5.5).
inline constexpr float kIndexFullScale = 11.f;

// Four voices are processed per 64-frame host block, and each voice's oscillator
// calls processCore twice, 64 core samples each: eight calls per host block.
inline constexpr int kCoreCallsPerVoiceBlock = 2;     // 96,000 core samples per second per voice at 48 kHz
inline constexpr float kRampPerSample = 1.f / 768.f;  // one-pole, about 8 ms at 96,000 samples per second

}  // namespace aalto2mod
