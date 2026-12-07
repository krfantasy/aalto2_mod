#pragma once

// Per-oscillator state and the knob values the FM / AM / timbre routes use.
//
// onVoiceOscillator runs on the audio thread, once per oscillator invocation and
// 64-sample block, just before the plugin calls the oscillator (the voice hook,
// 0x27c14). The hooks built on this file never allocate, lock, log or throw, and
// they initialise nothing on their first call: the state table is zero-initialised
// static storage, the four parameter paths are built at compile time, and the
// plugin-call table and the table's stale window are set by the load constructor.
// No thread-local storage either: for a dylib on Darwin it bootstraps lazily on
// first use in each thread.
//
// Several plugin instances may be processed on parallel threads, as Live does, so
// there is no process-wide "current" state: everything lives in the entry of the
// oscillator itself.

#include "dsp.hpp"
#include "ml_types.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <mach/mach_time.h>

namespace aalto2mod {

// One table entry, and the per-oscillator state the routes are built on. Plain and
// trivially constructible: the table is zero-initialised static storage, and an entry
// is never constructed or destroyed, only claimed. That is why Smoother has no default
// member initializer: a zeroed entry is a ready one, its smoother at 0.
struct OscState {
  const void* osc;                 // the owner; nullptr until the slot is first claimed
  uint64_t stamp;                  // the clock at the owner's last refresh
  float fm, am, timbreMod, index;  // the owner's knob values, refreshed every block
  Smoother amSmoother;             // the AM crossfade factor, carried from core call to core call
  Smoother tmSmoother;             // the timbre route's crossfade factor, likewise
};
static_assert(std::is_trivially_constructible_v<OscState>);
static_assert(std::is_trivially_copyable_v<OscState>);

// How many oscillators keep their own entry. An instance has four, one per voice, so
// 64 instances can be processed at the same time without sharing. Beyond that, the
// oscillator seen longest ago gives its entry up, and starts its AM or timbre
// crossfade over when it is processed again (README.md, "Known limits").
inline constexpr size_t kOscTableSize = 256;

// The table: every entry in one row. Trivial and zero-initialised, so that the
// production table is ready before anything runs, and a test can use one of its own.
struct OscTable {
  OscState slots[kOscTableSize];
};
static_assert(std::is_trivially_constructible_v<OscTable>);
static_assert(std::is_trivially_copyable_v<OscTable>);

// ---- The state table -------------------------------------------------------------------------

// The entry of `osc` in `table`: the one it owns already, or one claimed for it now.
// Only the voice hook claims, once per oscillator invocation.
//
// An entry stays its owner's until the owner has not been seen for longer than the
// window. Then its slot is free to be taken, and the owner, if it returns, finds its
// values back at zero. So instances that are unloaded, or not processed for a while,
// give their entries up without being told, and a new oscillator at a freed one's
// address inherits nothing from it.
//
// The claim takes the first of these that it can:
// - the oscillator's own slot, recognised by its pointer; a stale one is reset first;
// - a slot never claimed, in index order;
// - a stale slot, in index order;
// - when every slot is claimed and fresh, the one seen longest ago, the lower index
//   first when two were seen equally long ago. That is the only case in which an
//   oscillator that is being processed loses its entry.
// Every claim stamps the entry with `now` and resets its values. A slot is taken only
// through one atomic compare-exchange on its pointer, from the pointer that was seen
// with the stamp that made it a candidate, so a slot that changed under the claim is
// never taken: a lost exchange tries the next candidate.
//
// `staleTicks` is the window, in ticks of the clock `now` comes from. 0 means that
// nothing is stale: its value until the load constructor has set the window, and in a
// unit test that passes none.
// No allocation, no lock.
OscState& stateForAt(OscTable& table, const void* osc, uint64_t now, uint64_t staleTicks);

// The entry of `osc` in `table`, or nullptr when it has none. For the two hooks that
// run after the voice hook of the same oscillator invocation, which has just refreshed
// the entry. A lookup changes nothing: it moves no stamp, so it cannot keep an entry
// from going stale, and it never claims.
// No allocation, no lock.
OscState* lookupState(OscTable& table, const void* osc);

// One second in ticks of a clock whose tick is `numer` / `denom` nanoseconds, as
// mach_timebase_info reports it. 125/3, the timebase of this machine, makes a second
// 24'000'000 ticks.
uint64_t staleTicksFromTimebase(uint32_t numer, uint32_t denom);

// The production table, and its window in ticks of mach_absolute_time(). Both are
// zero-initialised static storage in osc_state.cpp, ready before anything runs. The
// window is 0, nothing is stale, until initStaleWindow has stored it.
extern OscTable g_oscTable;
extern std::atomic<uint64_t> g_staleTicks;

// Stores the window of the production table: one second, in ticks of
// mach_absolute_time(), from the timebase mach_timebase_info reports. Called once, from
// the load constructor: the timebase is read there and nowhere else.
void initStaleWindow();

// The voice hook's way to the entry of `osc`. The clock is read here, once per
// oscillator invocation, and nowhere else on the audio thread. On this machine
// mach_absolute_time() reads a counter register in user space: no system call, no
// lock. It has one system call, on the path for a clock the kernel has not
// calibrated; the kernel has calibrated this machine's (the state byte in the
// commpage is 3 here), so that path is not taken.
inline OscState& stateFor(const void* osc) {
  return stateForAt(g_oscTable, osc, mach_absolute_time(),
                    g_staleTicks.load(std::memory_order_relaxed));
}

// The two later hooks' way to the entry of `osc`: the entry, or nullptr when the
// oscillator has none. Without an entry they write nothing.
inline OscState* lookupState(const void* osc) {
  return lookupState(g_oscTable, osc);
}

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
// What a step on that row does to the sound is the plugin's own. Measured at the
// full index knob: when the gate closes mid-note the modulation fades out over about
// 20 ms, and when it opens the modulation is back within about 2 ms. Moving the index
// knob itself takes about 25 ms to get 95 % of the way, on either edge. The gate does
// not go through that ramp: the knob's value in the store is already at its target
// when the toggle moves. Either way the waveform never steps: no jump between two
// samples larger than the ones the FM sound makes anyway (tools/test_dsp.py, the FM
// toggle edges). A row zeroed from the start behaves exactly like an index of zero
// (the FM-off render is bit-identical to it).
//
// With the gate open, or when `rows` is null, nothing is written. The entry is never
// modified: the AM and timbre routes keep reading the index from it.
// No allocation, no lock, no log, no throw.
void applyFmGate(const OscState& st, float* rows);

// The voice hook body: stateFor, refreshOscState, applyFmGate, then the probe dump of
// the block's eight input rows, which is why the dump comes last: it shows the rows as
// the oscillator will receive them. It is the only hook that claims an entry and the
// only one that reads the clock. Called from aalto2mod_stub_voice, on the audio
// thread.
void onVoiceOscillator(const void* osc, const void* synth, float* rows);

// The after-core hook body: the probe dump, then the AM route. `carrier` is the
// buffer the oscillator core just wrote its 64 carrier samples to, `in7` the seventh
// input row (its siblings lie at fixed offsets from sp, which is `frameSp`), `mod`
// the modulator buffer the core kept, and `osc` the oscillator the core ran for.
// The hook finds its entry with lookupState, never claims, and writes nothing while
// the oscillator has none. With the owner's AM toggle on, the route crossfades the
// carrier in place toward the carrier times the modulator, as deep as
// depthFromIndex(index) says; with the toggle off, the default, and the crossfade back
// at zero, nothing is written. Called from aalto2mod_stub_after_core, on the audio
// thread.
void afterCore(float* carrier, const float* in7, const float* mod, const void* frameSp,
               const void* osc);

// The core-timbre hook body. Called inside AaltoOscillator::processCore, after the
// loop that made this half-block's modulator and before the code that consumes the
// timbre: `timbreArg` is the buffer of 64 timbre samples the core is about to read
// (its second argument, the timbre knob's position, 0…1), `mod` the 64 modulator
// samples the loop has just written, and `osc` the oscillator the core runs for. The
// hook finds its entry with lookupState, never claims, and writes nothing while the
// oscillator has none. With the owner's timbre toggle on, the route adds the modulator
// to the fold amount in place, around the knob's position and as deep as
// depthFromIndex(index) says; with the toggle off, the default, and the sweep back at
// zero, nothing is written. Called from aalto2mod_stub_core_timbre, on the audio
// thread.
void timbreMod(float* timbreArg, const float* mod, const void* osc);

// ---- How the hook stubs use this --------------------------------------------------------------

// No stub uses an assembly fast path. Each one saves the registers that are live at
// its site and calls C++: the voice hook claims the oscillator's entry with stateFor,
// and the two hooks after it look it up with lookupState and read or write it. A stub
// that needs the oscillator passes it itself: x19 + 0x160 at the voice site, x22 at
// the after-core site, x21 at the core-timbre site.
// The FM gate has no site of its own: it rides on the voice hook (applyFmGate).

}  // namespace aalto2mod
