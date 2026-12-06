#pragma once

// The pure sample-processing functions of the AM route: the knob's depth, the one-pole
// smoother that ramps the crossfade, and the crossfade itself. Nothing here knows the
// plugin: no addresses, no table, no state beyond the smoother the caller keeps, so
// the functions are plain arithmetic over one block of samples. They never allocate,
// lock, log or throw, and the audio thread calls them without any further care.

#include "dsp_facts.hpp"

namespace aalto2mod {

// The samples one AaltoOscillator::processCore call writes: 64, at the core's rate of
// 96,000 samples per second per voice (kRampPerSample is per one of these). The
// brief's kBlockSize2x.
inline constexpr int kCoreBlockSamples = 64;

// The depth the mod index knob stands for, as the parameter store reads it: real
// units, where the full knob is kIndexFullScale (11). Half the knob is half depth,
// and below zero or above the full knob the depth stays at 0 or 1.
float depthFromIndex(float indexReal);

// A one-pole smoother with one step per core sample: next(target) moves y toward
// target by kRampPerSample of the distance, so a step on the target becomes a ramp
// with a time constant of 768 core samples, about 8 ms.
//
// Toward a target of exactly 0, y becomes exactly 0 once its size is below 1e-6
// (-120 dBFS). A one-pole decay never reaches zero by itself, and a route has to be
// able to end: the after-core hook stops running a route once its smoother is zero.
// A non-zero target never snaps, however small.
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

}  // namespace aalto2mod
