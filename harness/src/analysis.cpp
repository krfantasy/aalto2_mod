// The measurements, implemented over interleaved float buffers. Nothing here pads or
// post-processes the audio: what the plugin wrote is what is measured.

#include "analysis.hpp"

#include <cmath>
#include <cstring>

namespace harness::analysis {

Stats stats(const std::vector<float>& samples, int channels)
{
    Stats result{};
    result.frames =
        channels > 0 ? static_cast<long long>(samples.size() / static_cast<size_t>(channels)) : 0;
    result.first_nonzero = -1;
    double sumSquares = 0.0;
    for (size_t i = 0; i < samples.size(); ++i) {
        const double x = samples[i];
        if (!std::isfinite(x)) {
            // Never let inf/nan reach peak or rms: they are reported in `nonfinite`.
            ++result.nonfinite;
            continue;
        }
        const double absolute = std::fabs(x);
        if (absolute > result.peak)
            result.peak = absolute;
        sumSquares += x * x;
    }
    result.rms =
        samples.empty() ? 0.0 : std::sqrt(sumSquares / static_cast<double>(samples.size()));
    if (result.nonfinite == 0) {
        for (long long frame = 0; frame < result.frames; ++frame) {
            bool anyNonZero = false;
            for (int ch = 0; ch < channels && !anyNonZero; ++ch)
                anyNonZero =
                    samples[static_cast<size_t>(frame) * static_cast<size_t>(channels) +
                            static_cast<size_t>(ch)] != 0.f;
            if (anyNonZero) {
                result.first_nonzero = frame;
                break;
            }
        }
    }
    return result;
}

Diff compare(const std::vector<float>& a, const std::vector<float>& b)
{
    Diff result{0.0, 0, 0};
    const size_t count = a.size() > b.size() ? a.size() : b.size();
    for (size_t i = 0; i < count; ++i) {
        const bool hasA = i < a.size();
        const bool hasB = i < b.size();
        // Bit-identical means the same float bits; -0.0f and 0.0f compare equal but are
        // different bits, so the diff of the integer representations decides.
        if (hasA && hasB && std::memcmp(&a[i], &b[i], sizeof(float)) == 0)
            continue;
        ++result.num_diff;
        if (!hasA || !hasB) {
            // A sample with no counterpart differs without forming a pair; it counts as
            // non-finite only when the one value present is non-finite.
            const float present = hasA ? a[i] : b[i];
            if (!std::isfinite(present))
                ++result.nonfinite_diff;
            continue;
        }
        if (!std::isfinite(a[i]) || !std::isfinite(b[i])) {
            // NaN and infinities have no finite |a - b|: count them, and never let
            // inf/nan into max_abs_diff (which is printed as JSON).
            ++result.nonfinite_diff;
            continue;
        }
        const double d = std::fabs(static_cast<double>(a[i]) - static_cast<double>(b[i]));
        if (d > result.max_abs_diff)
            result.max_abs_diff = d;
    }
    return result;
}

double
goertzelAmplitude(const std::vector<float>& samples, int channels, double sampleRate, double freq)
{
    const size_t frames = channels > 0 ? samples.size() / static_cast<size_t>(channels) : 0;
    if (frames == 0 || !std::isfinite(sampleRate) || !(sampleRate > 0.0) ||
        !std::isfinite(freq) || !(freq > 0.0) || freq >= sampleRate / 2.0)
        return 0.0;
    const double coeff = 2.0 * std::cos(2.0 * 3.14159265358979323846 * freq / sampleRate);
    double best = 0.0;
    for (int ch = 0; ch < channels; ++ch) {
        double s1 = 0.0, s2 = 0.0;
        for (size_t frame = 0; frame < frames; ++frame) {
            const double x = samples[frame * static_cast<size_t>(channels) + ch];
            if (!std::isfinite(x))
                continue; // non-finite samples do not contribute; keep JSON finite
            const double s = x + coeff * s1 - s2;
            s2 = s1;
            s1 = s;
        }
        const double power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
        const double amplitude =
            2.0 * std::sqrt(power < 0.0 ? 0.0 : power) / static_cast<double>(frames);
        if (std::isfinite(amplitude) && amplitude > best)
            best = amplitude;
    }
    return std::isfinite(best) ? best : 0.0;
}

} // namespace harness::analysis
