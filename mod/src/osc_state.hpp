#pragma once

// Per-oscillator state and the knob values the FM / AM / timbre routes use.
//
// onVoiceOscillator runs on the audio thread, once per oscillator invocation and
// 64-sample block, just before the plugin calls the oscillator (the voice hook,
// 0x27c14). The hooks built on this file never allocate, lock, log or throw, and they
// initialise nothing on their first call: the state table is zero-initialised
// static storage, the four parameter paths are built at compile time, and the
// plugin-call table and the table's stale window are set by the load constructor.
// The one thing a first call computes is the rates of a new entry's two vactrols,
// with the plugin's own calcCoeffs (tuneVactrols below), as the plugin computes them
// for its own when it is told its sample rate.
// No thread-local storage either: for a dylib on Darwin it bootstraps lazily on
// first use in each thread.
//
// Several plugin instances may be processed on parallel threads, as Live does, so
// there is no process-wide "current" state: everything lives in the entry of the
// oscillator itself. The table's lease (below) keeps an entry that an invocation is
// using out of every other thread's reach until that invocation is over.

#include "dsp.hpp"
#include "ml_types.hpp"

#include "aalto_build.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <mach/mach_time.h>

namespace aalto2mod {

// The oscillator's input block: eight rows of 64 floats, as processVoice lays it out
// (b203::kVoiceOscRows) and as the oscillator's call takes it through one pointer.
inline constexpr size_t kOscInputRows = b203::kVoiceOscRowCount;
inline constexpr size_t kOscInputRowFloats = b203::kVoiceRowStride / sizeof(float);
inline constexpr size_t kOscInputFloats = kOscInputRows * kOscInputRowFloats;

// One route's own state, of the two that smooth their depth through a vactrol: the AM
// route's and the timbre route's, each on its own, because each has a toggle of its own.
// Trivial, like everything in an entry.
struct RouteState {
    // The route's vactrol: the depth it stands at, carried from voice block to voice
    // block, and the rates it moves by. Tuned for OscState::vactrolOneOverRate.
    Vactrol vactrol;
    // What the vactrol made of the index row in the invocation being processed: one run
    // of the block form over the row's 64 host samples, taken once per invocation, at the
    // first core call in which the route runs (core_hooks.cpp), and read by both core
    // calls: the first draws on its first half and the second on its second.
    VactrolBlock block;
    // Which core call of the invocation the route is at: 0 for the first, which draws on
    // the first half of the row, and 1 for the second, which draws on the second. The
    // voice hook starts it over.
    uint8_t call;
    // Whether the vactrol has run for this invocation.
    bool stepped;
};
static_assert(std::is_trivially_copyable_v<RouteState>);
// The block form steps a vactrol over a whole row.
static_assert(kVactrolBlockSamples == static_cast<int>(kOscInputRowFloats));

// One table entry, and the per-oscillator state the routes are built on. Plain and
// trivially constructible: the table is zero-initialised static storage, and an entry
// is never constructed or destroyed, only claimed. That is why Vactrol has no default
// member initializer: a zeroed entry is safe as it stands, its vactrols moving by
// nothing. A claim then makes its vactrols what the plugin's constructor leaves, so
// that calcCoeffs has a rateScale to read, and they move by nothing until tuneVactrols
// gives them their rates.
//
// `osc` and `stamp` are the plain mirrors the single-threaded tests inspect. The
// authoritative owner is the `lease` word at the end; only the thread holding a pin on
// the entry reads or writes the rest of its fields.
struct OscState {
    const void* osc;                // the owner; nullptr until the slot is first claimed
    uint64_t stamp;                 // the clock at the owner's last refresh
    float fm, am, timbreMod, index; // the owner's knob values, refreshed every block
    // The AM route's state and the timbre route's: the depth each stands at and what its
    // vactrol made of the row. Both vactrols are tuned for vactrolOneOverRate, which is
    // 0 until the voice hook has tuned them.
    RouteState amRoute, tmRoute;
    float vactrolOneOverRate;
    // The timbre route's meter: the least and the greatest value the route left in the
    // timbre over one oscillator invocation, both of its core calls counted, from the
    // first core call in which the route ran until the timbre-meter hook took the pair.
    // tmMeterValid says whether a pair is waiting.
    float tmMeterMin, tmMeterMax;
    bool tmMeterValid;
    // The AM route's meter: the least and the greatest magnitude of the carrier's
    // amplitude factor |(1 - r) + r * mod| the route applied over one oscillator
    // invocation, clamped to 0…1, both of its core calls counted, from the first core
    // call in which the route ran until the carrier-out meter hook in processBlock
    // consumed the pair. A sample the route leaves dry counts as factor 1. The
    // publisher scales the pair by the carrier-out level it finds for the block; the
    // pair in the entry is the factor alone. amMeterValid says whether a pair is
    // waiting. The voice hook clears it at the start of every invocation.
    float amMeterMin, amMeterMax;
    bool amMeterValid;
    // The mod index row of the block the oscillator is being called with, as
    // processVoice laid it out: 64 host samples in real units, the knob and whatever is
    // patched into it. The voice hook copies it there at the start of every invocation.
    // It is what each route's vactrol is fed, sample for sample, read as the route's
    // mod depth (depthFromIndex in dsp.hpp): with the route's toggle on, the row; with
    // it off, zeros.
    float indexRow[kOscInputRowFloats];
    // The block the oscillator is called with while its FM gate is closed (gatedInput
    // below): its input block with the index row at zero. One per oscillator, so voices
    // gated on parallel threads never write into the same block.
    alignas(b203::kOscInputAlign) float gatedBlock[kOscInputFloats];
    // The lease: one atomic word holding the owner's address in bits 0…47 (zero for a
    // slot never claimed), the pin count in bits 48…55, and a generation in bits 56…63
    // that changes on every pin, unpin and claim. Plain storage, accessed only through
    // std::atomic_ref, so an entry and the table stay trivially copyable. A pin is a
    // lease a thread must hold before it touches any other field of the entry; a slot
    // with pins cannot be claimed by another thread. See "The state table" below.
    uint64_t lease;
    // True from the voice hook until the timbre-meter hook ends the invocation: the
    // voice hook keeps its pin across the oscillator call as this invocation's lease.
    // It is only changed by the voice hook or the terminal hook, each while pinned.
    bool voiceLease;
};
static_assert(std::is_trivially_constructible_v<OscState>);
static_assert(std::is_trivially_copyable_v<OscState>);
// A core call draws on half of the index row, and the two halves are the row.
static_assert(
    kHostSamplesPerCoreCall * kCoreCallsPerVoiceBlock == static_cast<int>(kOscInputRowFloats)
);
// The stepped blocks of an entry are where the block form writes its pairs of 16 bytes.
static_assert(alignof(OscState) >= 16);
static_assert(offsetof(OscState, lease) % alignof(uint64_t) == 0);

// The vactrol is the plugin's object: 32 bytes, its members where its code reads and
// writes them (AaltoOscillator::setSampleRate stores oneOverRate at +0xe4 of the
// oscillator, the first vactrol's +0x04).
static_assert(sizeof(Vactrol) == b203::kVactrolSize);
static_assert(offsetof(Vactrol, rateScale) == 0x00);
static_assert(offsetof(Vactrol, oneOverRate) == 0x04);
static_assert(offsetof(Vactrol, coefUp) == 0x08);
static_assert(offsetof(Vactrol, coefDown) == 0x0c);
static_assert(offsetof(Vactrol, coefScale) == 0x10);
static_assert(offsetof(Vactrol, level) == 0x14);
static_assert(offsetof(Vactrol, two) == 0x18);
static_assert(offsetof(Vactrol, y) == 0x1c);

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
//
// One table is shared by every plugin instance in the process and may be used by
// several audio threads at once. Each slot is protected by a lease: an atomic word
// holding the owner oscillator's address, a pin count and a generation counter (the
// layout is in OscState). A thread may read or write a slot's values only while it
// holds a pin on it. Pinning a known owner, releasing a pin and claiming a slot are
// each one atomic compare-exchange on the lease; nothing waits on a lock.
//
// - The voice hook's acquisition pins the slot for the whole oscillator invocation,
//   claiming one if needed. It keeps that pin until the timbre-meter hook ends the
//   invocation. So the entry stays the oscillator's across its call: the gated input
//   block may safely point into it, and the hooks during and after the core find it.
// - The hook bodies take a StatePin, an RAII pin. While any pin is held on a slot no
//   other thread can claim it: reclamation skips every slot with a non-zero pin count.
//   A lookup that changes nothing (`lookupPinnedState`) pins the entry for the length of
//   the hook; it moves no stamp, so it cannot keep an entry from going stale.
// - A new owner claims the first of these slots it can, as the lease stands at its CAS:
//     1. a slot never claimed (owner zero), in index order;
//     2. an unpinned stale slot, in index order;
//     3. an unpinned fresh slot, the one with the oldest stamp, the lower index first
//        when two stamps are equal.
//   Pinned slots are never candidates, so an invocation in flight cannot lose its
//   entry. If every slot is pinned, acquisition fails and touches none of them: the
//   voice hook runs that call dry, without a gated block or routes. The terminal hook
//   of an invocation releases its pin, so this needs more than 256 invocations in flight
//   at the same moment.
// - The oscillator's own slot is kept, and pinned, without a claim. Its stamp is then
//   set to `now`; when it was already stale its values are reset first. An entry whose
//   owner has been absent for longer than the window, or an unpinned entry chosen by
//   the oldest-stamp rule when the table is full, is given to a new owner reset. So a
//   new oscillator at a freed one's address inherits nothing once the window has passed.
//
// `staleTicks` is the window, in ticks of the clock `now` comes from. 0 means that
// nothing is stale: its value until the load constructor has set the window, and in a
// unit test that passes none.
// No allocation, no lock, no thread-local storage.

// An RAII pin on one table entry. Move-only. While it holds a slot, the slot's owner
// cannot change and its values cannot be reset by another thread; the destructor
// releases the pin. The production hooks use this type so that no path returns while
// still touching an unpinned entry.
class StatePin {
public:
    StatePin() noexcept = default;
    ~StatePin();
    StatePin(StatePin&& other) noexcept;
    StatePin& operator=(StatePin&& other) noexcept;
    StatePin(const StatePin&) = delete;
    StatePin& operator=(const StatePin&) = delete;

    OscState* get() const noexcept { return slot_; }
    OscState& operator*() const noexcept { return *slot_; }
    OscState* operator->() const noexcept { return slot_; }
    explicit operator bool() const noexcept { return slot_ != nullptr; }

    // Releases the pin, if any, and empties this object. Safe to call more than once.
    void reset() noexcept;

private:
    friend StatePin acquireStateAt(OscTable&, const void*, uint64_t, uint64_t);
    friend StatePin lookupPinnedState(OscTable&, const void*);
    friend OscState* acquireVoiceStateAt(OscTable&, const void*, uint64_t, uint64_t);

    explicit StatePin(OscState* slot) noexcept : slot_(slot) {}
    OscState* disarm() noexcept
    {
        OscState* const slot = slot_;
        slot_ = nullptr;
        return slot;
    }
    OscState* slot_ = nullptr;
};

// Pins the entry of `osc` in `table`, claiming one for it now if it has none. This is
// the general acquisition behind serial helpers and tests: it takes one pin, owned by
// the returned StatePin. It never waits: if every slot is pinned it returns an empty
// pin. The entry is stamped with `now`, reset at a claim, and reset when the
// oscillator's own entry was stale.
// No allocation, no lock, no log, no throw.
StatePin acquireStateAt(OscTable& table, const void* osc, uint64_t now, uint64_t staleTicks);

// Pins the entry already owned by `osc`, if any, for the life of the returned pin.
// Never claims, resets, stamps or otherwise changes an entry. This is how the route and
// meter hooks reach the entry of their oscillator invocation.
// No allocation, no lock, no log, no throw.
StatePin lookupPinnedState(OscTable& table, const void* osc);

// The voice hook's acquisition: pins and, if needed, claims the entry of `osc` at `now`,
// as acquireStateAt does, then leaves the pin held for the whole oscillator invocation
// (OscState::voiceLease). If an earlier invocation of the same oscillator left its
// lease held (no terminal hook was called), that earlier pin is dropped and this pin
// becomes the invocation's, so repeated calls do not accumulate pins. The caller must
// call releaseVoiceLease once the invocation is over; nullptr means no slot was free
// and nothing was acquired or changed.
// No allocation, no lock, no log, no throw.
OscState* acquireVoiceStateAt(OscTable& table, const void* osc, uint64_t now, uint64_t staleTicks);

// Ends the voice invocation's lease on `st`: releases the invocation pin held since
// acquireVoiceStateAt, if one is held. Does nothing when `st` has no voice lease. The
// caller must still hold its own pin while calling this (the timbre-meter hook does),
// so the entry cannot be reclaimed between this release and the hook's last use.
// No allocation, no lock, no log, no throw.
void releaseVoiceLease(OscState& st);

// Serial helpers for tests and quiescent setup only. `lookupState` returns the entry of
// `osc` or nullptr without pinning it; `stateForAt` takes and releases a pin before it
// returns. Neither may be used while another thread can claim or reset the table:
// dereferencing the result without a StatePin held is safe only when the table is
// quiescent. The audio hooks use acquireVoiceState and lookupPinnedState above.
// `stateForAt` yields until a pin is available if every slot is pinned; it is never called
// on the audio path. No allocation, no lock, no thread-local storage.
OscState& stateForAt(OscTable& table, const void* osc, uint64_t now, uint64_t staleTicks);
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

// The voice hook's way to the pinned entry of `osc`. The clock is read here, once per
// oscillator invocation, and nowhere else on the audio thread. On this machine
// mach_absolute_time() reads a counter register in user space: no system call, no
// lock. It has one system call, on the path for a clock the kernel has not
// calibrated; the kernel has calibrated this machine's (the state byte in the
// commpage is 3 here), so that path is not taken.
inline OscState* acquireVoiceState(const void* osc)
{
    return acquireVoiceStateAt(
        g_oscTable, osc, mach_absolute_time(), g_staleTicks.load(std::memory_order_relaxed)
    );
}

// The serial form, for tests and quiescent setup. See stateForAt and lookupState.
inline OscState& stateFor(const void* osc)
{
    return stateForAt(
        g_oscTable, osc, mach_absolute_time(), g_staleTicks.load(std::memory_order_relaxed)
    );
}

// The serial raw lookup, for tests and quiescent inspection. Production hooks use the
// pinned lookup below. Without a pinned entry they write nothing.
inline OscState* lookupState(const void* osc)
{
    return lookupState(g_oscTable, osc);
}

// The later hooks' way to the entry of `osc`: a pin on the entry, or an empty pin when
// the oscillator has none. Held for the hook's duration; without an entry it writes
// nothing.
inline StatePin lookupPinnedState(const void* osc)
{
    return lookupPinnedState(g_oscTable, osc);
}

// Reads osc/fm, osc/am, osc/timbre_mod and osc/index from the parameter store of
// `synth` into the entry, through `api`. The values are real: index is 0…11. It is the
// knob's own value that lands in `index`; the routes take their depth from the entry's
// index row instead, which the patch may have moved.
void refreshOscState(const ml::Api& api, OscState& st, const void* synth);

// ---- The routes' vactrols --------------------------------------------------------------------

// The oneOverRate of the oscillator's own first vactrol: 1 over the sample rate the
// plugin tuned it for, which is the host's (b203::kOscVactrolOneOverRate). Read from
// the plugin's object, so the mod never has to be told the rate itself.
// No allocation, no lock.
float oscillatorOneOverRate(const void* osc);

// Gives the entry's two vactrols their rates, for the rate the plugin steps its own at,
// whose oneOverRate is `oneOverRate`: the oscillator's store, then the plugin's
// calcCoeffs on each — what AaltoOscillator::setSampleRate does for its own
// (0x176484–0x1764ac). A route's vactrol is stepped as the oscillator's own is, once per
// host sample of a voice block through the block form, so it is tuned as the
// oscillator's own is, for the host rate. What it is fed is the route's own: the mod
// depth, 0…1, where the oscillator's is fed the index row as it stands.
//
// Nothing is done while the entry is tuned for the rate it is given, so the cost is
// three sinf calls per vactrol, once per rate: when the voice hook first sees an
// oscillator, or claims its entry anew, or the plugin is told another rate. What the
// vactrols stand at is kept. A rate that is not a finite positive number tunes
// nothing, and an entry that was never tuned moves by nothing: its routes stay dry.
// No allocation, no lock, no log, no throw.
void tuneVactrols(OscState& st, float oneOverRate, const ml::Api& api);

// ---- The FM gate -----------------------------------------------------------------------------

// True when the owner of `st` has its FM toggle off, so the mod index must not reach
// the carrier's pitch. Depends on fm alone: fm below one half closes the gate.
bool fmGateCloses(const OscState& st);

// The block the oscillator is to be called with in place of its input block `rows`: the
// eight rows as processVoice laid them out, of which row kRowIndex is the mod index.
//
// While the gate is open that is `rows` itself, and nothing is written anywhere.
//
// While the gate is closed it is the entry's own gatedBlock: `rows` copied, with row
// kRowIndex set to zero and nothing else changed. `rows` itself is never written, and
// that is the point of the copy. The block is the plugin's own, on processVoice's
// stack, and the plugin reads it once more after the oscillator call: while the editor
// is open, a min/max pass over the eight rows (0x27d28–0x28264) stores the least and
// the greatest value of each row in the voice, and the index row's pair is what the mod
// index knob's meter is drawn from, the needle that follows whatever is modulating the
// knob. Zeroing the row in that block cut the modulation off from the oscillator and
// from the meter together, so with FM off the needle stood still. The oscillator
// cannot tell the two apart: it copies the block it is called with into its own frame
// at the top of its call (0x177e58–0x17822c) and never writes to it.
//
// What a zero index row does to the sound is the plugin's own. Measured at the full
// index knob: when the gate closes mid-note the modulation's depth fades over about
// 25 ms, to 21 dB down, and when it opens the modulation is back within a millisecond.
// That is the oscillator's doing: before the core it smooths the index row with the
// first of the two ml::Vactrols it keeps, the class the AM and timbre routes reuse
// (dsp_facts.hpp), and the row the gate hands over is what that vactrol is fed. Moving
// the index knob itself takes about 25 ms to get 95 % of the way, on either edge. The
// gate does not go through that ramp: the knob's value in the store is already at its
// target when the toggle moves. Either way the waveform never steps: no jump between
// two samples larger than the ones the FM sound makes anyway (tools/test_dsp.py, the
// FM toggle edges). A zero index row behaves exactly like an index of zero (the FM-off
// render is bit-identical to it).
//
// The copy is made on every call while the gate is closed, because processVoice fills
// the rows anew before each one. It is 2 KB, aligned as the oscillator's loads need
// (b203::kOscInputAlign). A null `rows` comes back as it is, whatever the toggle. The
// other values of the entry are never modified: the routes take their depth from the
// entry's index row, which is the plugin's own row whether the gate is open or closed.
// No allocation, no lock, no log, no throw.
const float* gatedInput(OscState& st, const float* rows);

// The index row of `rows`, the oscillator's input block as processVoice laid it out,
// kept in the entry for the routes: kRowIndex, its 64 host samples, copied bit for bit.
// The routes feed their vactrols the row as the patch leaves it, the knob and whatever
// is patched into the knob, as the oscillator's own FM does. So the row is read from
// the plugin's block itself and before the FM gate hands over a gated copy of it:
// gated, that copy carries the index row at zero, and with FM off the routes are to
// follow the row all the same. Both routes are put back at the first core call of an
// invocation, their vactrols not yet stepped for it, and the AM meter a previous
// invocation may have left is cleared: a new invocation measures its own pair. A null
// `rows` leaves the entry an empty row: nothing to modulate. Nothing else of the entry
// is modified.
// No allocation, no lock, no log, no throw.
void keepIndexRow(OscState& st, const float* rows);

// The voice hook body: acquireVoiceState, refreshOscState, tuneVactrols, keepIndexRow,
// gatedInput, then the probe dump of the eight rows of the block handed over, which is
// why the dump comes last: it shows the rows as the oscillator will receive them. It is
// the only hook that claims an entry; it reads the clock once per invocation, and it
// keeps the invocation's pin until the timbre-meter hook releases it. If every entry is
// pinned, it returns `rows` untouched (dry, as stock). Returns the block the oscillator
// is to be called with. `api` is the table the knob values and the vactrol rates are
// read through. Called from aalto2mod_stub_voice, on the audio thread.
const float*
onVoiceOscillator(const void* osc, const void* synth, const float* rows, const ml::Api& api);

// The same through the plugin's own call table: the form the stub calls.
inline const float* onVoiceOscillator(const void* osc, const void* synth, const float* rows)
{
    return onVoiceOscillator(osc, synth, rows, ml::pluginApi());
}

// ---- The routes and the index row ------------------------------------------------------------
//
// Each of the two route hooks runs twice per oscillator invocation, once per core call,
// and finds the half of its route's stepped block that the core call draws on: the
// first core call over the first half, the second over the second
// (kHostSamplesPerCoreCall). At the first of the two in which the route runs, the
// route's vactrol is run over the entry's index row, the whole of it, through the
// plugin's block form — the oscillator's own step, on the same row the oscillator's own
// FM vactrol is fed, read by the route as its mod depth, 0…1 — and not again in the
// invocation. The depth of a route is the row's own depth, sample by sample, and no
// longer the knob's stored value: with the knob at zero and an envelope patched into
// the mod index, the oscillator's FM follows the envelope, and so do the routes, and
// the timbre dial's trail with them.

// The after-core hook body: the probe dump, then the AM route. `carrier` is the
// buffer the oscillator core just wrote its 64 carrier samples to, `in7` the seventh
// input row (its siblings lie at fixed offsets from sp, which is `frameSp`), `mod`
// the modulator buffer the core kept, `osc` the oscillator the core ran for, and `api`
// the table the route's vactrol steps through.
// The hook pins its entry with lookupPinnedState for its own duration, never claims, and
// writes nothing while the oscillator has none. With the owner's AM toggle on, the
// route crossfades the
// carrier in place toward the carrier times the modulator, as deep as its vactrol's
// run over the index row says (applyAm in dsp.cpp); with the toggle off, the default,
// and the vactrol still at zero, nothing is written. When the route runs, the same
// call folds the least and greatest magnitude of its amplitude factor over the block
// into the entry's AM meter (foldAmMeter). Called from
// aalto2mod_stub_after_core, on the audio thread.
void afterCore(
    float* carrier, const float* in7, const float* mod, const void* frameSp, const void* osc,
    const ml::Api& api
);

// The core-timbre hook body. Called inside AaltoOscillator::processCore, after the
// loop that made this half-block's modulator and before the code that consumes the
// timbre: `timbreArg` is the buffer of 64 timbre samples the core is about to read
// (its second argument, the timbre knob's position, 0…1), `mod` the 64 modulator
// samples the loop has just written, `osc` the oscillator the core runs for, and `api`
// the table the route's vactrol steps through.
// The hook pins its entry with lookupPinnedState for its own duration, never claims, and
// writes nothing while the oscillator has none. With the owner's timbre toggle on, the
// route adds the
// modulator to the fold amount in place, around the knob's position and as deep as
// its vactrol's run over the index row says (applyTimbreMod in dsp.cpp), and folds the
// block into the entry's timbre meter; with the toggle off, the default, and the
// vactrol still at zero, nothing is written. Called from
// aalto2mod_stub_core_timbre, on the audio thread.
void timbreMod(float* timbreArg, const float* mod, const void* osc, const ml::Api& api);

// The timbre-meter hook body. Called from aalto2mod_stub_timbre_meter at the end of
// the oscillator stage of AaltoSynth::processVoice, after the plugin's own modulation
// meter has stored the timbre knob's pair. `osc` is the oscillator the stage ran for
// (x19 + 0x160) and `voiceX19` is x19, the voice at + b203::kVoiceX19Offset.
//
// The plugin meters the timbre row as the knob and the patch left it, before the route
// adds the modulator inside the oscillator, so its dial does not show the route. The
// FM'd pitch is not metered that way: the oscillator returns the pitch as modulated,
// and processVoice meters that row. This hook gives the timbre the same. When the route
// ran in this invocation, the pair timbreMod measured is stored over the plugin's own,
// and the plugin's publisher and the timbre dial's drawing take it from there. What
// the route swept is the mod index as the patch left it, so the dial moves with an
// envelope or an LFO patched into the mod index where the pitch dial moves under FM.
//
// The pair belongs to its invocation alone. The hook takes it whether or not it stores
// it, so nothing of one oscillator invocation shows in the next. It stores only when
// the plugin's pass ran in this call, which the voice's editor byte says: with the
// editor closed the meters stand as the plugin leaves them. The hook pins its entry
// with lookupPinnedState, never claims, releases the voice invocation's pin first, and
// writes nothing while the oscillator has none or no pair is waiting. It runs once per
// invocation regardless of whether the editor is open. Audio thread: no allocation, no
// lock, no log, no throw.
void timbreMeter(const void* osc, void* voiceX19);

// The AM-meter hook body. Called from aalto2mod_stub_am_meter in AaltoSynth::processBlock,
// in the publisher's pass over the plugin's table, for every entry whose meter has one
// voice: at 0x2017c, after the publisher has computed that entry's pair from its smoothed
// parameter signal and before it checks the editor byte. `synth` is x19, the synthesizer;
// `index` is x27, the table entry's index; `pair` points at the two floats the publisher
// is about to check, least then greatest (sp + 0x5c0).
//
// The carrier's output level, osc/carrier_out, is entry 68 and draws one voice: its meter
// is not read from a voice's meter rows, but from the smoothed parameter signal of the
// block. The AM route multiplies the carrier inside the oscillator, after the core, so
// the stock pair does not show it. For entry 68 this hook gathers the AM meter pair each
// of the synthesizer's eight oscillators produced in this block — consuming it, valid
// or not, so no pair lingers into the next block — and, when at least one voice measured
// one, replaces the pair by the carrier-out level times the amplitude range the AM route
// left the carrier at. The result is the least and greatest carrier amplitude over the
// block, scaled by the amplitude dial's own level: the dial's trail follows the AM
// route, per block, across every active voice. With no AM meter pair waiting the stock
// pair stands untouched; the helper returns at once for every other table entry.
// No allocation, no lock, no log, no throw.
void amMeter(const void* synth, int index, float* pair);

// ---- How the hook stubs use this --------------------------------------------------------------

// No stub uses an assembly fast path. Each one saves the registers that are live at
// its site and calls C++: the voice hook acquires the oscillator's entry with
// acquireVoiceState and keeps its pin as the invocation lease; the three hooks after it
// pin the entry with lookupPinnedState, and the timbre-meter hook releases the lease.
// A stub that needs the oscillator passes it itself: x19 + 0x160 at the voice site and
// at the timbre-meter site, x22 at the after-core site, x21 at the core-timbre site.
// The AM-meter stub, in processBlock's publisher, is given the synthesizer (x19), the
// table entry index (x27) and the pair's address in the frame; it pins each of the
// synthesizer's oscillators in turn to read and consume its AM meter. The FM gate has no
// site of its own: it rides on the voice hook (gatedInput).

} // namespace aalto2mod
