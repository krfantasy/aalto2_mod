#pragma once

// Per-oscillator state and the knob values the FM / AM / timbre routes use.
//
// onVoiceOscillator runs on the audio thread, once per oscillator invocation and
// 64-sample block, just before the plugin calls the oscillator (the voice hook,
// 0x27c14). The hooks built on this file never allocate, lock, log or throw, and
// they initialise nothing on their first call: the state table is zero-initialised
// static storage, the four parameter paths are built at compile time, and the
// plugin-call table is warmed by the load constructor. No thread-local storage
// either: for a dylib on Darwin it bootstraps lazily on first use in each thread.
//
// Several plugin instances may be processed on parallel threads, as Live does, so
// there is no process-wide "current" state: everything lives in the entry of the
// oscillator itself.

#include "dsp.hpp"
#include "ml_types.hpp"

#include <cstddef>
#include <type_traits>

namespace aalto2mod {

// One table entry, and the per-oscillator state the later tasks build on. Plain
// and trivially constructible: the table is zero-initialised static storage, and an
// entry is never constructed or destroyed, only claimed. That is why Smoother has no
// default member initializer: a zeroed entry is a ready one, its smoother at 0.
struct OscState {
  const void* osc;                 // the owner; nullptr while the slot is free
  float fm, am, timbreMod, index;  // the owner's knob values, refreshed every block
  Smoother amSmoother;             // the AM crossfade factor, carried from core call to core call
  Smoother tmSmoother;             // the timbre route's crossfade factor, likewise
};
static_assert(std::is_trivially_constructible_v<OscState>);
static_assert(std::is_trivially_copyable_v<OscState>);

// The table size: more distinct oscillators than this replace the oldest claims,
// under the cursor rule documented at stateFor.
inline constexpr size_t kOscTableSize = 64;

// The entry of `osc`, claiming one when the oscillator is new.
//
// The table is one static array of kOscTableSize slots, and a slot is claimed with
// a single atomic compare-exchange on its pointer, so that two threads can never
// hand one slot to two oscillators:
// - an oscillator that already owns a slot gets that slot;
// - a new one takes the first free slot in index order;
// - when the table is full it replaces the slot at a cursor that starts at 0 and
//   advances by one per replacement (the 65th distinct oscillator takes slot 0, the
//   66th slot 1, and so on), exchanging the pointer it saw for its own. A thread
//   that loses an exchange, because the slot changed under it, retries with the
//   next candidate.
// A claim resets the entry's values. From then on the entry is written only by the
// thread that owns the oscillator. No allocation, no lock.
OscState& stateFor(const void* osc);

// Reads osc/fm, osc/am, osc/timbre_mod and osc/index from the parameter store of
// `synth` into the entry, through `api`. The values are real: index is 0…11.
void refreshOscState(const ml::Api& api, OscState& st, const void* synth);

// The same through the plugin's own call table: the form the audio thread uses.
inline void refreshOscState(OscState& st, const void* synth) {
  refreshOscState(ml::pluginApi(), st, synth);
}

// ---- The FM gate -----------------------------------------------------------------------------

// True when the owner of `st` has its FM toggle off, so the mod index must not reach
// the carrier's pitch. Depends on fm alone: fm below one half closes the gate.
bool fmGateCloses(const OscState& st);

// Cuts the mod index off from the oscillator when the gate closes. The index knob
// reaches the oscillator only through one of its eight input rows, `rows` being the
// first of them as processVoice laid them out, so this sets the 64 floats of row
// kRowIndex to zero and touches nothing else.
//
// What a step on that row does to the sound is the plugin's own: the row passes
// through the oscillator's smoother, which attacks fast and releases slowly like a
// vactrol. So when the gate closes mid-note the modulation fades out over about
// twenty milliseconds, and when it opens the modulation is at full depth within a
// millisecond or two. Either way the waveform itself never steps: no
// sample-to-sample jump larger than the one the FM sound makes anyway. A row zeroed
// from the start behaves exactly like an index of zero (the FM-off render is
// bit-identical to it).
//
// With the gate open, or when `rows` is null, nothing is written. The entry is never
// modified: the AM and timbre routes keep reading the index from it.
// No allocation, no lock, no log, no throw.
void applyFmGate(const OscState& st, float* rows);

// The voice hook body: stateFor, refreshOscState, applyFmGate, then the probe dump of
// the block's eight input rows, which is why the dump comes last: it shows the rows as
// the oscillator will receive them. Called from aalto2mod_stub_voice, on the audio
// thread.
void onVoiceOscillator(const void* osc, const void* synth, float* rows);

// The after-core hook body: the probe dump, then the AM route. `carrier` is the
// buffer the oscillator core just wrote its 64 carrier samples to, `in7` the seventh
// input row (its siblings lie at fixed offsets from sp, which is `frameSp`), `mod`
// the modulator buffer the core kept, and `osc` the oscillator the core ran for: the
// owner of the entry, the same pointer onVoiceOscillator refreshed. With the owner's
// AM toggle on, the route crossfades the carrier in place toward the carrier times
// the modulator, as deep as depthFromIndex(index) says; with the toggle off, the
// default, and the crossfade back at zero, nothing is written. Called from
// aalto2mod_stub_after_core, on the audio thread.
void afterCore(float* carrier, const float* in7, const float* mod, const void* frameSp,
               const void* osc);

// The core-timbre hook body. Called inside AaltoOscillator::processCore, after the
// loop that made this half-block's modulator and before the code that consumes the
// timbre: `timbreArg` is the buffer of 64 timbre samples the core is about to read
// (its second argument, the timbre knob's position, 0…1), `mod` the 64 modulator
// samples the loop has just written, and `osc` the oscillator the core runs for: the
// owner of the entry, the same pointer onVoiceOscillator refreshed. With the owner's
// timbre toggle on, the route adds the modulator to the fold amount in place, around
// the knob's position and as deep as depthFromIndex(index) says; with the toggle off,
// the default, and the sweep back at zero, nothing is written. Called from
// aalto2mod_stub_core_timbre, on the audio thread.
void timbreMod(float* timbreArg, const float* mod, const void* osc);

// ---- How the hook stubs use this --------------------------------------------------------------

// No stub uses an assembly fast path. Each one saves the registers that are live at
// its site and calls C++, which looks the oscillator up with stateFor and reads or
// writes its entry. A stub that needs the oscillator passes it itself: x19 + 0x160 at
// the voice site, x22 at the after-core site, x21 at the core-timbre site.
// The FM gate has no site of its own: it rides on the voice hook (applyFmGate).

}  // namespace aalto2mod
