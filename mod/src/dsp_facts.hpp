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

// The smoother of the AM and the timbre routes is the plugin's own ml::Vactrol, run as
// AaltoOscillator runs the two it keeps: one for its index row, which reaches the core
// as in7, and one for its timbre row, which reaches it as in2 (dsp.hpp has the layout
// and the step, aalto_build.hpp the two functions, and
// docs/research/aalto-2.0.3-arm64.md, "ml::Vactrol", the reading of the plugin's). The
// Aalto manual documents the design ("it slews up much faster than down, and has a
// complex nonlinear decay"); the Buchla 259 it descends from drives its modulation
// indices through VTL5C3/2 vactrols.
//
// The oscillator is called once per voice block with 64 host samples to a row, and
// steps each of its vactrols once per invocation: the whole row, through the block
// form, tuned for the host rate. A route's vactrol is run just so, over the index row
// (tuneVactrols and core_hooks.cpp): once per voice block, the whole row, the block
// form, the host rate. What it is fed is the route's own, the mod depth as the routes
// have always taken it from the row: the index over the full knob, 0…1 (depthFromIndex).
// The 0…11 of the index is the FM's scale, the oscillator's own vactrol's to work in;
// a ring modulation and a fold amount have a depth of 0…1, half the knob being half.
//
// Measured on 2026-12-13:
// - In the running plugin, through the harness: a build of this code with a diagnostic
//   dump (never in the tree) recorded the index row each oscillator was given and the
//   two routes' vactrols and stepped blocks, once per invocation. The plugin's own
//   calcCoeffs and block form, called by address in the pristine binary and run over
//   the recorded rows as the routes read them, returned what each route's vactrol held,
//   bit for bit, in every record: 8,398 invocations of a 3 s render at 48 kHz with FM,
//   AM and timbre_mod on and all three switched off at 0.5 s; 4,136 at 44.1 kHz and
//   9,004 at 96 kHz; 3,004 with envelope 2 patched into the mod index; 4,504 with the
//   knob moved in a held note; 4,504 in a control with AM and FM switched off at
//   different instants.
// - From the rendered audio, at 48 kHz, with the modulator standing still: the AM
//   route's depth at the ends of the six core calls after its switch-off, and at the
//   ends of blocks 7, 18, 24, 54, 100 and 336 after it, is what the plugin's own
//   vactrol stands at on the same depth, to within a per cent (tools/test_dsp.py).
// - The curve, at 48 kHz, from the full depth: a rise 63 % done in 0.21 ms and 99 % in
//   0.88 ms; a release half done in 7.25 ms, 20 dB down in 48 ms, 40 dB in 424 and
//   60 dB in 1.88 s; and no cut-off — in float the release stops moving at 91.6 s, at
//   3.5e-41, and is never exactly zero (dsp_tests.cpp has the tables).
// - What is left of a route after its switch-off, under the dry sound's peak, with FM
//   off and the index full: AM 36 dB in the second after the switch, 69 dB in the
//   fifth; bit-identical to the route-off render again 12.6 s after the switch. Timbre,
//   the knob at the bottom of its range: 17 dB and 49 dB, and bit-identical again
//   15.0 s after the switch.

} // namespace aalto2mod
