// The measurements over interleaved float samples: level stats, a bitwise diff and a
// Goertzel amplitude at one frequency.

#ifndef HARNESS_ANALYSIS_HPP
#define HARNESS_ANALYSIS_HPP

#include <cstddef>
#include <vector>

namespace harness::analysis {

struct Stats {
    long long frames;        // frames (all channels together)
    double peak;             // largest absolute finite sample (0 when none is finite)
    double rms;              // over every sample of every channel; non-finite values
                             // contribute 0 so the result always stays finite
    long long first_nonzero; // frame index of the first non-zero frame, -1 when silent
                             // or when any sample is non-finite
    long long nonfinite;     // non-finite samples, counted per sample
};

/// `samples` is interleaved; `channels` samples per frame.
Stats stats(const std::vector<float>& samples, int channels);

struct Diff {
    double max_abs_diff;      // largest |a - b| over differing pairs where both are finite
    long long num_diff;       // samples that are not bit-identical, counted per sample
    long long nonfinite_diff; // differing samples where at least one value is non-finite
};

/// Compares two interleaved sample buffers of any lengths, per sample. `num_diff` counts
/// every sample that is not bit-identical, including samples past the shorter buffer's
/// end; `nonfinite_diff` counts differing samples where at least one side is non-finite;
/// `max_abs_diff` only considers differing pairs where both sides exist and are finite,
/// so non-finite values and extra samples never contribute to it.
Diff compare(const std::vector<float>& a, const std::vector<float>& b);

/// Goertzel amplitude of `freq` over `channels`-interleaved `samples`, reported as the
/// larger channel amplitude (the peak amplitude of a sine at `freq`).
double
goertzelAmplitude(const std::vector<float>& samples, int channels, double sampleRate, double freq);

} // namespace harness::analysis

#endif // HARNESS_ANALYSIS_HPP
