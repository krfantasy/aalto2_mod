#pragma once

// The pure sample-processing functions of the AM and the timbre route: the vactrol that
// ramps the crossfade, the crossfade itself, and the timbre sweep. The vactrol is the
// plugin's own ml::Vactrol: the state below mirrors its layout, and its math is the
// plugin's code, handed in as a function pointer — its block form, the one the plugin's
// oscillator steps its own two with. So this layer still knows no address and no table,
// and the unit tests run it against the reference implementation of the fake table.
// Nothing here allocates, locks, logs or throws, and the audio thread calls it without
// any further care.

#include "dsp_facts.hpp"

namespace aalto2mod {

// The samples one AaltoOscillator::processCore call writes: 64, at the core's rate of
// kCoreCallsPerVoiceBlock host samples' worth per host sample. A route's crossfade holds
// one vactrol value for the kCoreCallsPerVoiceBlock core samples after each host sample
// of its row.
inline constexpr int kCoreBlockSamples = 64;

// The host samples of the oscillator's index row that one core call draws on: the
// oscillator runs its kCoreCallsPerVoiceBlock core calls over the 64 host samples of a
// voice block, the first over the first half of every row and the second over the
// second, so each host sample stands for the kCoreCallsPerVoiceBlock core samples
// after it.
inline constexpr int kHostSamplesPerCoreCall = kCoreBlockSamples / kCoreCallsPerVoiceBlock;

// The samples the plugin's oscillator hands a vactrol at once: one row of its input
// block, the 64 host samples of a voice block. The block form's loop (0x166ec4–0x166f20)
// counts off 0x100 bytes of them.
inline constexpr int kVactrolBlockSamples = 64;

// What a vactrol's run returns: the kVactrolBlockSamples stepped values, one per input
// sample. The plugin's ml::SignalBlock, 256 bytes; the form's paired 16-byte stores
// (0x166e88–0x166ea4) need its address 16 bytes aligned.
//
// No default member initializer, for the reason Vactrol below has none.
struct alignas(16) VactrolBlock {
    float samples[kVactrolBlockSamples];
};

// Whether any of the kHostSamplesPerCoreCall host samples of `index` gives a route
// something to modulate at: readings in real units, of which one greater than zero is
// enough, wherever it stands. A row of zeros, of readings below the knob or of NaNs
// gives none.
bool indexRowHasDepth(const float* index);

// The mod depth of a route, as it always was: the mod index knob's reading in real
// units, where the full knob is kIndexFullScale (11), taken as 0…1. Half the knob is
// half depth, and below zero or above the full knob the depth stays at 0 or 1. A
// reading that is not greater than zero is depth 0, a NaN included.
//
// The 0…11 of the index is the FM's scale — the oscillator's own vactrol is fed the row
// in it — and means nothing to a ring modulation or to a fold amount. What a route's
// vactrol is fed, and what it holds, is the depth.
float depthFromIndex(float indexReal);

// The plugin's ml::Vactrol, layout mirrored (aalto_build.hpp has its functions):
// 32 bytes that the plugin's own calcCoeffs and block form work on. Its constructor
// leaves rateScale 1 and the six members after oneOverRate zero (0x166d0c); a claim
// makes an entry's the same with oneOverRate zero too, which is tuned for nothing.
//
// Tuning is the plugin's: oneOverRate is 1 over the rate the vactrol is stepped at —
// the host's, once per host sample — and calcCoeffs makes of it three one-pole
// coefficients, each for its cutoff — 800 Hz, 15.2 Hz and 0.152 Hz at rateScale 1:
//
//   coefUp    sin(2pi (0.16 / (1e-4 (1 + rateScale)))        oneOverRate)  the rise
//   coefDown  sin(2pi (0.16 / (5e-4 + 0.01 rateScale))       oneOverRate)  the release, lit
//   coefScale sin(2pi (0.16 / (rateScale + 0.05))            oneOverRate)  the release, dark
//
// and stores level 0.5 and two 2.0. In time, in a route as in the plugin: a rise has
// covered 63 % of its way in a fifth of a millisecond and 99 % in under one. A release
// is an exponential of about 10 ms while y is above level; from there down it blends
// toward a rate a hundred times slower, so that the last of it takes seconds: the
// photoresistor's memory, and the "complex nonlinear decay" of the Aalto manual.
//
// y is the depth the route stands at, 0…1, carried from voice block to voice block.
//
// No default member initializer: a struct that holds a Vactrol stays trivially
// constructible, so an array of them can be zero-initialised static storage. A local
// one is therefore uninitialized until it is given its start, as in `Vactrol v{};`.
struct Vactrol {
    float rateScale;   // +0x00
    float oneOverRate; // +0x04
    float coefUp;      // +0x08
    float coefDown;    // +0x0c
    float coefScale;   // +0x10
    float level;       // +0x14
    float two;         // +0x18
    float y;           // +0x1c
};

// What the plugin's ml::Vactrol::operator()(const ml::SignalBlockArrayBase<float>&) is,
// as the routes hold it: x0 the object, x1 the kVactrolBlockSamples input samples, and
// the block of stepped values as the result — 256 bytes, so through the hidden x8, as
// the Path results of the call table are (ml_types.hpp). It reads the object's rates and
// its value, writes its value and the block, and nothing else. Each of its kVactrolBlockSamples
// steps is the step of process(float) at 0x166e14, instruction for instruction.
using VactrolProcessBlockFn = VactrolBlock (*)(void* self, const float* x);

// One voice block of a route's vactrol: the block form over the kVactrolBlockSamples
// samples of `index`, the mod index row as the oscillator is given it, each read as the
// route's mod depth (depthFromIndex), so that the vactrol follows the depth of the row
// sample by sample.
//
// With the route's toggle off the row is not its to follow, and the vactrol is given
// zeros instead, as the FM gate gives the oscillator's own when FM is off: it releases.
// A sample that is not greater than zero is zero. The plugin's rows are held at 0 from
// below (processVoice), so this changes nothing the plugin produces; but a NaN, should
// one ever arrive, must not become the vactrol's value, which it would then never leave.
void stepRouteVactrol(
    Vactrol& v, bool enabled, const float* index, VactrolBlock& out,
    VactrolProcessBlockFn processBlock
);

// The AM route over one block, in place: the carrier goes from dry to the carrier
// times the modulator, `carrier[i] *= (1 - r[i]) + r[i] * mod[i]`. `r[i]` is one value
// of the route's vactrol, the depth it stands at, held for the kCoreCallsPerVoiceBlock
// core samples after each host sample: `stepped` holds the kHostSamplesPerCoreCall of
// them that this core call draws on, the route's block for the voice block
// (stepRouteVactrol), and core sample `i` reads `stepped[i / kCoreCallsPerVoiceBlock]`
// — as the oscillator holds its own vactrol's values for its FM depth
// (docs/probe-results.md).
//
// A sample whose crossfade factor is not above 0 — exactly 0, or not a number at all —
// is not written, not even multiplied by 1. So the route switched on over a row at zero
// changes nothing, bit for bit, a modulator sample of inf or NaN never reaches the
// carrier while the route is off, and should a vactrol ever hold a NaN the route goes
// dry rather than NaN. A factor that is merely tiny — and after a switch-off the vactrol's value
// never comes back to exactly zero, only down to where it stops changing, below -400 dB
// — writes the sample: with the factor that small the arithmetic rounds to the dry
// sample for any modulator of ordinary size, so the write changes nothing either.
void applyAm(float* carrier, const float* mod, const float* stepped);

// The timbre route over one block, in place. `timbreArg` is the fold amount the
// oscillator core is about to consume, one sample per core sample: the timbre knob's
// position itself, 0…1 (kTimbreArgMin…kTimbreArgMax). The modulator is added to it
// around the knob's position, `t'[i] = clamp(t[i] + r[i] * mod[i], 0, 1)`: at full
// depth the fold amount swings the knob's whole range to either side of where the knob
// stands. `r` is read from `stepped` as applyAm reads it, and a sample whose r is not
// above 0 is not written, as there.
//
// The clamp keeps the argument inside the knob's range. It is two comparisons rather
// than std::clamp on purpose: a result that is not a number (a NaN modulator sample, or
// a NaN already in the buffer) fails the first comparison and becomes 0, where
// std::clamp would hand the NaN on to the waveshaper.
void applyTimbreMod(float* timbreArg, const float* mod, const float* stepped);

} // namespace aalto2mod
