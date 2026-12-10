#pragma once

// The pure sample-processing functions of the AM and the timbre route: the knob's
// depth, the vactrol-style smoother that ramps the crossfade, the crossfade itself,
// and the timbre sweep. Nothing here knows the plugin: no addresses, no table, no
// state beyond the smoother the caller keeps, so the functions are plain arithmetic
// over one block of samples. They never allocate, lock, log or throw, and the audio
// thread calls them without any further care.

#include "dsp_facts.hpp"

namespace aalto2mod {

// The samples one AaltoOscillator::processCore call writes: 64, at the core's rate of
// 96,000 samples per second per voice (the smoother's rates are per one of these).
inline constexpr int kCoreBlockSamples = 64;

// The depth the mod index knob stands for, as the parameter store reads it: real
// units, where the full knob is kIndexFullScale (11). Half the knob is half depth,
// and below zero or above the full knob the depth stays at 0 or 1. A reading that is
// not greater than zero is depth 0, a NaN included.
float depthFromIndex(float indexReal);

// A vactrol-style one-pole smoother, one step per core sample: next(target) moves y
// toward target by the attack rate of the distance while rising and by the release
// rate while falling — up with a time constant of about three milliseconds, down with
// one of about ten, like the vactrols of the Buchla 259 and Aalto's own depth
// smoothers (dsp_facts.hpp has the rates and where they were measured).
//
// Toward a target of exactly 0, y becomes exactly 0 once its size is below 1e-6
// (-120 dBFS), about 144 ms after the fall began. A one-pole decay never reaches zero
// by itself, and a route has to be able to end: the after-core hook stops running a
// route once its smoother is zero. A non-zero target never snaps, however small.
//
// No default member initializer: a struct that holds a Smoother stays trivially
// constructible, so an array of them can be zero-initialised static storage. A local
// one is therefore uninitialized until it is given its start, as in `Smoother s{0.f}`.
struct Smoother {
    float y;
    float next(float target);
};

// The AM route over one block, in place: the carrier goes from dry to the carrier
// times the modulator, `carrier[i] *= (1 - r[i]) + r[i] * mod[i]`, with r the
// smoother's value after one more step toward `depth * enabled` for each sample.
// `depth` is 0…1 (depthFromIndex) and `enabled` 1 or 0; when the route is switched
// off mid-ramp the caller keeps calling with `enabled` 0 until the smoother is zero.
//
// A sample whose crossfade factor is exactly 0 is not written at all, not even
// multiplied by 1. So the route switched on with the index at zero changes nothing,
// bit for bit, and a modulator sample of inf or NaN never reaches the carrier while
// the route is off.
void applyAm(float* carrier, const float* mod, float depth, float enabled, Smoother& s);

// The timbre route over one block, in place. `timbreArg` is the fold amount the
// oscillator core is about to consume, one sample per core sample: the timbre knob's
// position itself, 0…1 (kTimbreArgMin…kTimbreArgMax). The modulator is added to it
// around the knob's position, `t'[i] = clamp(t[i] + r[i] * mod[i], 0, 1)`: at full
// depth the fold amount swings the knob's whole range to either side of where the
// knob stands. `r` is the smoother's value after one more step toward
// `depth * enabled` for each sample, as with applyAm; a sample whose r is exactly 0 is
// not written at all, so the route switched on with the index at zero changes
// nothing, bit for bit.
//
// The clamp keeps the argument inside the knob's range. It is two comparisons rather
// than std::clamp on purpose: a result that is not a number (a NaN modulator sample, or
// a NaN already in the buffer) fails the first comparison and becomes 0, where
// std::clamp would hand the NaN on to the waveshaper.
void applyTimbreMod(float* timbreArg, const float* mod, float depth, float enabled, Smoother& s);

} // namespace aalto2mod
