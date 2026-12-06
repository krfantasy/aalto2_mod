#pragma once

// Per-oscillator state and the knob values the FM / AM / timbre routes will use.
//
// onVoiceOscillator runs on the audio thread, once per active voice and 64-sample
// block, just before the plugin calls the oscillator (the voice hook, 0x27c14). It
// must never allocate, lock, log or throw, and must not initialise anything on its
// first call: the state table is zero-initialised static storage, the four parameter
// paths are built at compile time, and the plugin-call table is warmed by the load
// constructor.

#include "ml_types.hpp"

#include <cstddef>
#include <cstdint>

namespace aalto2mod {

// The values one voice's oscillator works with, refreshed every block from the
// plugin's parameter store. Read by the asm fast paths of the later tasks, so the
// layout is fixed: osc at 0, fm at 8, am at 12, timbreMod at 16, index at 20.
struct CurrentOsc {
  const void* osc;
  float fm, am, timbreMod, index;
};

static_assert(offsetof(CurrentOsc, osc) == 0);
static_assert(offsetof(CurrentOsc, fm) == 8);
static_assert(offsetof(CurrentOsc, am) == 12);
static_assert(offsetof(CurrentOsc, timbreMod) == 16);
static_assert(offsetof(CurrentOsc, index) == 20);

// Written only in onVoiceOscillator; the C-linkage name keeps the layout visible to
// the assembly fast paths of the later tasks.
extern "C" CurrentOsc g_aalto2mod_current;

// One table entry per oscillator. The later tasks hang per-voice working state
// (phase gates, ramp positions) next to the pointer; this task only makes the table
// keep the pointers.
struct OscState {
  const void* osc;
};

// The table size: more distinct oscillators than this reuse the oldest entry, under
// the round-robin rule documented at stateFor.
inline constexpr size_t kOscTableSize = 64;

// The table entry for `osc`, creating it when it is new. A table with room appends;
// a full table replaces the slot at a round-robin cursor that starts at slot 0, so
// the 65th distinct oscillator takes slot 0 and every pointer that is in the table
// keeps its own entry from then on.
OscState& stateFor(const void* osc);

// Reads the four knob values of `synth`'s parameter store into `c` (osc is left as
// the caller set it): osc/fm, osc/am, osc/timbre_mod and osc/index.
void refreshOscState(CurrentOsc& c, const void* synth);

// The voice hook body: stateFor, refreshOscState, g_aalto2mod_current and the probe
// dump of the block's eight input rows. Called from aalto2mod_stub_voice, on the
// audio thread.
void onVoiceOscillator(const void* osc, const void* synth, const void* rows);

// The after-core hook body: the probe dump only in this task. `carrier` is the
// buffer the oscillator core just wrote its 64 carrier samples to, `in7` the seventh
// input row (its siblings lie at fixed offsets from sp, which is `frameSp`), `mod`
// the modulator buffer the core kept. Called from aalto2mod_stub_after_core, on the
// audio thread.
void afterCore(float* carrier, const float* in7, const float* mod, const void* frameSp);

}  // namespace aalto2mod
