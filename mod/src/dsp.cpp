#include "dsp.hpp"

namespace aalto2mod {

bool indexRowHasDepth(const float* index)
{
    for (int i = 0; i < kHostSamplesPerCoreCall; ++i) {
        // A reading above zero is something to modulate at, the rest is not. A NaN
        // fails the comparison.
        if (index[i] > 0.f) {
            return true;
        }
    }
    return false;
}

float depthFromIndex(float indexReal)
{
    // A NaN fails every comparison, so the clamp would hand it through as a depth; a
    // route handed one would carry its vactrol to NaN, and a NaN is never exactly 0, so
    // the route would never come to rest. Below the knob is what such a reading is.
    if (!(indexReal > 0.f)) {
        return 0.f;
    }
    return indexReal > kIndexFullScale ? 1.f : indexReal / kIndexFullScale;
}

void stepRouteVactrol(
    Vactrol& v, bool enabled, const float* index, VactrolBlock& out,
    VactrolProcessBlockFn processBlock
)
{
    // The row the vactrol is to be given, on the stack: it is spent with the call.
    float targets[kVactrolBlockSamples];
    for (int i = 0; i < kVactrolBlockSamples; ++i) {
        targets[i] = enabled ? depthFromIndex(index[i]) : 0.f;
    }
    out = processBlock(&v, targets);
}

void applyAm(float* carrier, const float* mod, const float* stepped)
{
    for (int i = 0; i < kCoreBlockSamples; ++i) {
        const float r = stepped[i / kCoreCallsPerVoiceBlock];
        if (!(r > 0.f)) {
            // No depth: the sample stays as the core wrote it. A value that is not a
            // number is no depth either, and fails the comparison.
            continue;
        }
        carrier[i] *= (1.f - r) + r * mod[i];
    }
}

void applyTimbreMod(float* timbreArg, const float* mod, const float* stepped)
{
    for (int i = 0; i < kCoreBlockSamples; ++i) {
        const float r = stepped[i / kCoreCallsPerVoiceBlock];
        if (!(r > 0.f)) {
            // No depth: the sample stays as the resampler drew it. A value that is not a
            // number is no depth either, and fails the comparison.
            continue;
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
