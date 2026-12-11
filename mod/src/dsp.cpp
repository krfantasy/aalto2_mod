#include "dsp.hpp"

#include <algorithm>
#include <cmath>

namespace aalto2mod {

namespace {

// Below this a vactrol that decays toward zero is zero: -120 dBFS. Where the cut lands
// is the plugin's curve's to say. A release leaves the fast part of its way in about
// ten milliseconds and is then slowed toward a hundredth of its rate, so the cut comes
// about nine seconds after the switch-off: the curve is below -40 dB half a second in
// and below -60 dB after not quite two.
constexpr float kSnapToZero = 1e-6f;

} // namespace

float depthFromIndex(float indexReal)
{
    // A NaN fails every comparison, so the clamp would hand it through as a depth; a
    // route handed one would carry its vactrol to NaN, and a NaN is never exactly 0, so
    // the route would never come to rest. Below the knob is what such a reading is.
    if (!(indexReal > 0.f)) {
        return 0.f;
    }
    return std::clamp(indexReal / kIndexFullScale, 0.f, 1.f);
}

bool indexRowHasDepth(const float* index)
{
    for (int i = 0; i < kHostSamplesPerCoreCall; ++i) {
        // As depthFromIndex reads it: a reading above zero is a depth, the rest is not.
        if (index[i] > 0.f) {
            return true;
        }
    }
    return false;
}

float stepVactrol(Vactrol& v, float target, VactrolProcessFn process)
{
    const float y = process(&v, target);
    if (target == 0.f && std::fabs(y) < kSnapToZero) {
        v.y = 0.f;
    }
    return v.y;
}

// The depth of the index row at core sample `i`, 0…1: the host sample the core sample
// stands for, read as the knob is read.
float depthAt(const float* index, int i)
{
    return depthFromIndex(index[i / kCoreCallsPerVoiceBlock]);
}

void applyAm(
    float* carrier, const float* mod, const float* index, float enabled, Vactrol& v,
    VactrolProcessFn process
)
{
    for (int i = 0; i < kCoreBlockSamples; ++i) {
        const float r = stepVactrol(v, depthAt(index, i) * enabled, process);
        if (r == 0.f) {
            continue; // exactly dry: the sample stays as the core wrote it
        }
        carrier[i] *= (1.f - r) + r * mod[i];
    }
}

void applyTimbreMod(
    float* timbreArg, const float* mod, const float* index, float enabled, Vactrol& v,
    VactrolProcessFn process
)
{
    for (int i = 0; i < kCoreBlockSamples; ++i) {
        const float r = stepVactrol(v, depthAt(index, i) * enabled, process);
        if (r == 0.f) {
            continue; // nothing to add: the sample stays as the resampler drew it
        }
        float value = timbreArg[i] + r * mod[i];
        if (!(value > 0.f)) {
            value = 0.f; // below the range, or not a number at all
        }
        else if (value > 1.f) {
            value = 1.f;
        }
        timbreArg[i] = value;
    }
}

} // namespace aalto2mod
