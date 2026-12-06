#pragma once

// The oscillator probe: with AALTO2MOD_PROBE_DIR set at load time, the two audio
// hooks dump the oscillator's input and output buffers to that directory, so that
// the offline analysis can measure which argument carries the timbre control.
//
// All file I/O lives here, so that the audio-path files (osc_state, voice,
// core_hooks) stay allocation-free by inspection. The three environment variables
// are read once, in the load constructor; when the directory is not set the hooks
// do no I/O at all. Enabled writes use open/write/close on a stack path buffer:
// no allocation, no stdio locks, nothing thrown. The call counter below is plain:
// the probe is a diagnostic for the single-threaded offline harness, not for a
// host that processes instances in parallel.

#include <cstddef>
#include <cstdint>

namespace aalto2mod::probe {

// Buffer names the dumps write, in one flat namespace: the core call writes
// "carrier", "mod" and "in1"…"in9"; the voice hook writes "row0"…"row7".
inline constexpr size_t kCoreBufferCount = 11;  // carrier, mod, in1..in9
inline constexpr size_t kRowCount = 8;          // row0..row7
inline constexpr size_t kFrameSize = 64;        // floats per dumped buffer

// Reads AALTO2MOD_PROBE_DIR, AALTO2MOD_PROBE_CALLS (default "1:6") and
// AALTO2MOD_PROBE_BUFFERS (default "all") and stores them. Called once, from the
// load constructor; never on the audio thread.
void init();

// True when AALTO2MOD_PROBE_DIR was set at load time.
bool enabled();

// onVoiceOscillator's dump: the eight input rows at `rows` (row k at
// rows + 0x100·k, 64 floats each) as voice_<n>_row<k>.f32 under the number n of
// the voice's first core call, and one "voice <n> <index>" line in index_param.txt.
void dumpVoice(const void* rows, float index);

// afterCore's dump: advances the call counter, writes core_<n>_<name>.f32 for the
// buffers that are on (carrier, mod and in1..in9 from `frameSp`'s fixed offsets),
// and one "core <n> <index>" line in index_param.txt. The counter counts every
// processCore call from the first: four voices per host block, two calls each.
void dumpCore(const void* frameSp, const float* carrier, const float* mod,
              float index);

}  // namespace aalto2mod::probe
