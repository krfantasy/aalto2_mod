#pragma once

// Facts measured by the oscillator probe (Task 7) and pinned by the controller's
// ruling on that measurement. The numbers and the step analysis are in
// docs/probe-results.md; tools/analyze_probe.py re-derives them from the dumps
// and exits non-zero if a scenario stops matching.

namespace aalto2mod {

// The timbre control arrives on in2, which processCore keeps in x2 from its
// entry at 0x176560 and first reads at 0x176aa8, so nothing consumes it before
// the core-timbre hook site at 0x17674c.
inline constexpr int kTimbreArgNo = 2;                 // in2, held in x2 at the core-timbre site
inline constexpr float kTimbreArgMin = 0.f;            // the argument is the timbre knob position itself
inline constexpr float kTimbreArgMax = 1.f;
inline constexpr float kIndexFullScale = 11.f;         // the parameter store holds real units (measured 11.0 / 5.5)
inline constexpr int kCoreCallsPerHostBlock = 4;       // 64 core samples each: 192,000 core samples per second at 48 kHz
inline constexpr float kRampPerSample = 1.f / 1536.f;  // one-pole, about 8 ms at 192,000 core samples per second

}  // namespace aalto2mod
