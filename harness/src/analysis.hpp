// The measurements over interleaved float samples: level stats, a bitwise diff and a
// Goertzel amplitude at one frequency.

#ifndef HARNESS_ANALYSIS_HPP
#define HARNESS_ANALYSIS_HPP

#include <cstddef>
#include <vector>

namespace harness::analysis {

struct Stats {
  long long frames;        // frames (all channels together)
  double peak;             // largest absolute sample
  double rms;              // over every sample of every channel
  long long first_nonzero; // frame index of the first non-zero frame, -1 when silent
  long long nonfinite;     // non-finite samples, counted per sample
};

/// `samples` is interleaved; `channels` samples per frame.
Stats stats (const std::vector<float>& samples, int channels);

struct Diff {
  double max_abs_diff;
  long long num_diff;  // samples that are not bit-identical, counted per sample
};

/// Compares two interleaved sample buffers of the same length, per sample.
Diff compare (const std::vector<float>& a, const std::vector<float>& b);

/// Goertzel amplitude of `freq` over `channels`-interleaved `samples`, reported as the
/// larger channel amplitude (the peak amplitude of a sine at `freq`).
double goertzelAmplitude (const std::vector<float>& samples, int channels, double sampleRate,
                          double freq);

}  // namespace harness::analysis

#endif  // HARNESS_ANALYSIS_HPP
