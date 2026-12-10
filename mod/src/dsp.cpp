#include "dsp.hpp"

#include <algorithm>
#include <cmath>

namespace aalto2mod {

namespace {

// Below this a smoother that decays toward zero is zero: -120 dBFS. At the release
// rate the cut lands about 144 ms after the switch-off, nearly fourteen time
// constants in.
constexpr float kSnapToZero = 1e-6f;

} // namespace

float depthFromIndex(float indexReal)
{
    // A NaN fails every comparison, so the clamp would hand it through as a depth; a
    // route handed one would ramp its smoother to NaN and never fade out again. Below
    // the knob is what such a reading is.
    if (!(indexReal > 0.f)) {
        return 0.f;
    }
    return std::clamp(indexReal / kIndexFullScale, 0.f, 1.f);
}

float Smoother::next(float target)
{
    // A vactrol slews up much faster than down, so one rate per direction: rising
    // toward the depth takes the attack, falling back to dry the release. The
    // direction never flips mid-ramp — the one-pole approaches its target from one
    // side — so one comparison at the top is the whole steering.
    const float k = target > y ? kAttackPerSample : kReleasePerSample;
    y += k * (target - y);
    if (target == 0.f && std::fabs(y) < kSnapToZero) {
        y = 0.f;
    }
    return y;
}

void applyAm(float* carrier, const float* mod, float depth, float enabled, Smoother& s)
{
    const float target = depth * enabled;
    for (int i = 0; i < kCoreBlockSamples; ++i) {
        const float r = s.next(target);
        if (r == 0.f) {
            continue; // exactly dry: the sample stays as the core wrote it
        }
        carrier[i] *= (1.f - r) + r * mod[i];
    }
}

void applyTimbreMod(float* timbreArg, const float* mod, float depth, float enabled, Smoother& s)
{
    const float target = depth * enabled;
    for (int i = 0; i < kCoreBlockSamples; ++i) {
        const float r = s.next(target);
        if (r == 0.f) {
            continue; // nothing to add: the sample stays as the resampler drew it
        }
        float v = timbreArg[i] + r * mod[i];
        if (!(v > 0.f)) {
            v = 0.f; // below the range, or not a number at all
        }
        else if (v > 1.f) {
            v = 1.f;
        }
        timbreArg[i] = v;
    }
}

} // namespace aalto2mod
