#pragma once

// The pure sample-processing functions of the AM and the timbre route: the knob's
// depth, the vactrol that ramps the crossfade, the crossfade itself, and the timbre
// sweep. The vactrol is the plugin's own ml::Vactrol: the state below mirrors its
// layout, and its math is the plugin's code, handed in as a function pointer. So this
// layer still knows no address and no table, and the unit tests run it against the
// reference implementation of the fake table. Nothing here allocates, locks, logs or
// throws, and the audio thread calls it without any further care.

#include "dsp_facts.hpp"

namespace aalto2mod {

// The samples one AaltoOscillator::processCore call writes: 64, at the core's rate of
// kCoreCallsPerVoiceBlock host samples' worth per host sample. A route steps its
// vactrol once per one of them, and tunes it for that rate (dsp_facts.hpp).
inline constexpr int kCoreBlockSamples = 64;

// The host samples of the oscillator's index row that one core call draws on: the
// oscillator runs its kCoreCallsPerVoiceBlock core calls over the 64 host samples of a
// voice block, the first over the first half of every row and the second over the
// second, so each host sample stands for the kCoreCallsPerVoiceBlock core samples
// after it.
inline constexpr int kHostSamplesPerCoreCall = kCoreBlockSamples / kCoreCallsPerVoiceBlock;

// The depth the mod index knob stands for, as the parameter store reads it: real
// units, where the full knob is kIndexFullScale (11). Half the knob is half depth,
// and below zero or above the full knob the depth stays at 0 or 1. A reading that is
// not greater than zero is depth 0, a NaN included.
float depthFromIndex(float indexReal);

// Whether any of the kHostSamplesPerCoreCall host samples of `index` gives a route a
// depth: readings in real units, of which one greater than zero is enough, wherever it
// stands. A row of zeros, of readings below the knob or of NaNs gives none.
bool indexRowHasDepth(const float* index);

// The plugin's ml::Vactrol, layout mirrored (aalto_build.hpp has its two functions):
// 32 bytes that the plugin's own calcCoeffs and process work on. Its constructor
// leaves rateScale 1 and the six members after oneOverRate zero (0x166d0c); a claim
// makes an entry's the same with oneOverRate zero too, which is tuned for nothing.
//
// Tuning is the plugin's: oneOverRate is 1 over the rate the vactrol is stepped at —
// the host rate for the plugin's own, the core rate for a route's — and calcCoeffs
// makes of it three one-pole coefficients, each for its cutoff — 800 Hz, 15.2 Hz and
// 0.152 Hz at rateScale 1:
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
// y is the crossfade factor the route stands at, carried from core call to core call.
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

// What the plugin's ml::Vactrol::process(float) is, as the routes hold it: x0 the
// object, s0 the sample, s0 back the new y. It reads the object's rates and y and
// writes y, and nothing else.
using VactrolProcessFn = float (*)(void* self, float x);

// One step of a route's vactrol toward `target`, through the plugin's process, and
// what next() was to the smoother the mod had before: toward a target of exactly 0 the
// value becomes exactly 0 once its size is below 1e-6 (-120 dBFS). The plugin's curve
// takes about nine seconds to get there, and the plugin's own vactrols never have to:
// the oscillator reads their rows for as long as it runs. A route does: its hook stops
// running it once its vactrol is zero. A non-zero target never snaps, however small.
float stepVactrol(Vactrol& v, float target, VactrolProcessFn process);

// The AM route over one block, in place: the carrier goes from dry to the carrier
// times the modulator, `carrier[i] *= (1 - r[i]) + r[i] * mod[i]`, with r the vactrol's
// value after one more step toward `depth[i] * enabled` for each sample. `depth[i]` is
// depthFromIndex of the index row's host sample the core sample `i` stands for: the
// mod index as the plugin hands it to the oscillator, the knob and whatever is patched
// into it, in real units. So the route follows a patch on the mod index as the FM does,
// and takes the row no deeper than the full knob. `index` holds the
// kHostSamplesPerCoreCall host samples of the row this core call draws on. `enabled` is
// 1 or 0; when the route is switched off mid-fade the caller keeps calling with
// `enabled` 0 until the vactrol is zero.
//
// A sample whose crossfade factor is exactly 0 is not written at all, not even
// multiplied by 1. So the route switched on over a row at zero changes nothing, bit
// for bit, and a modulator sample of inf or NaN never reaches the carrier while the
// route is off.
void applyAm(
    float* carrier, const float* mod, const float* index, float enabled, Vactrol& v,
    VactrolProcessFn process
);

// The timbre route over one block, in place. `timbreArg` is the fold amount the
// oscillator core is about to consume, one sample per core sample: the timbre knob's
// position itself, 0…1 (kTimbreArgMin…kTimbreArgMax). The modulator is added to it
// around the knob's position, `t'[i] = clamp(t[i] + r[i] * mod[i], 0, 1)`: at full
// depth the fold amount swings the knob's whole range to either side of where the
// knob stands. `r` is the vactrol's value after one more step toward
// `depth[i] * enabled` for each sample, the depth taken from the index row as applyAm
// takes it; a sample whose r is exactly 0 is not written at all, so the route switched
// on over a row at zero changes nothing, bit for bit.
//
// The clamp keeps the argument inside the knob's range. It is two comparisons rather
// than std::clamp on purpose: a result that is not a number (a NaN modulator sample, or
// a NaN already in the buffer) fails the first comparison and becomes 0, where
// std::clamp would hand the NaN on to the waveshaper.
void applyTimbreMod(
    float* timbreArg, const float* mod, const float* index, float enabled, Vactrol& v,
    VactrolProcessFn process
);

} // namespace aalto2mod
