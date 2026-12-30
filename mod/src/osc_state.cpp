#include "osc_state.hpp"

#include "aalto_build.hpp"
#include "dsp_facts.hpp"
#include "log.hpp"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <thread>

#include <mach/mach_time.h>

namespace aalto2mod {

// The production table, and the window after which an entry of it is stale, in ticks
// of mach_absolute_time(). Both are zero-initialised static storage: every slot starts
// unclaimed, the window starts at 0, which means nothing is stale, and nothing here is
// constructed or initialised at run time. The table is 744 KB: 2 KB of each entry its
// gated block, and 512 bytes the two stepped blocks of its routes.
OscTable g_oscTable;
std::atomic<uint64_t> g_staleTicks{0};

namespace {

// A slot's lease is one 64-bit word, stored in OscState::lease as plain bytes and
// touched only through atomic_ref, so entries and the table remain trivially copyable:
//
//   bits  0…47  the owner oscillator's address; zero until the slot is first claimed
//   bits 48…55  how many threads currently hold a pin on the slot (0…255)
//   bits 56…63  a generation, incremented on every pin, unpin and claim
//
// Atomics on this word are lock-free on arm64. The generation is what makes a
// compare-exchange from a word read earlier safe even if a pin has come and gone
// meanwhile: the pin count alone would return to the same value, but the generation
// does not, so a reclaimer cannot mistake a slot it judged stale or old for the fresh
// state an owner has just written and released. The pin count changes only as part of
// the same exchange that changes the generation.
//
// Ownership changes only by a CAS whose expected word has a zero pin count; a new
// owner's CAS goes straight from zero pins to one, its own initialization pin. So a
// slot with a pin can never be claimed, and no thread reads or resets a slot's values
// without a pin of its own.
using LeaseWord = std::atomic_ref<uint64_t>;
using SlotStamp = std::atomic_ref<uint64_t>;
static_assert(LeaseWord::is_always_lock_free);
static_assert(SlotStamp::is_always_lock_free);

constexpr uint64_t kOwnerMask = (uint64_t{1} << 48) - 1;
constexpr uint64_t kPinUnit = uint64_t{1} << 48;
constexpr uint64_t kGenUnit = uint64_t{1} << 56;
constexpr uint64_t kMaxPins = uint64_t{0xff};

constexpr uint64_t pinsOf(uint64_t leaseWord)
{
    return (leaseWord >> 48) & kMaxPins;
}

const void* ownerOf(uint64_t leaseWord)
{
    return reinterpret_cast<const void*>(leaseWord & kOwnerMask);
}

uint64_t ownerBits(const void* osc)
{
    return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(osc)) & kOwnerMask;
}

uint64_t nextGeneration(uint64_t leaseWord)
{
    return ((leaseWord >> 56) + 1) & kMaxPins;
}

uint64_t leaseOf(OscState& slot)
{
    return LeaseWord(slot.lease).load(std::memory_order_acquire);
}

uint64_t stampOf(OscState& slot)
{
    return SlotStamp(slot.stamp).load(std::memory_order_relaxed);
}

enum class PinOutcome {
    pinned,  // the pin count went up by one; the caller holds a pin
    changed, // the owner is no longer `osc`; nothing was changed
    full,    // 255 pins are held on this slot; nothing was changed
};

// Takes one pin on `slot`, which must already be owned by `osc`. The CAS only succeeds
// while the owner is still `osc`, so a slot that changed owner under the read is never
// pinned. On success it acquires the release of the previous unpin, and publishes later
// writes through the release of the matching unpin.
PinOutcome pinSlot(OscState& slot, const void* osc)
{
    LeaseWord lease(slot.lease);
    uint64_t word = lease.load(std::memory_order_acquire);
    for (;;) {
        if (ownerOf(word) != osc) {
            return PinOutcome::changed;
        }
        if (pinsOf(word) == kMaxPins) {
            return PinOutcome::full;
        }
        const uint64_t next = word + kPinUnit + kGenUnit;
        if (lease.compare_exchange_weak(
                word, next, std::memory_order_acquire, std::memory_order_acquire
            )) {
            return PinOutcome::pinned;
        }
    }
}

// Releases one pin on `slot`, and publishes the caller's writes on it. Only called for
// a pin this thread took, or for a voice invocation's pin on the invoking thread.
void unpinSlot(OscState& slot) noexcept
{
    LeaseWord lease(slot.lease);
    uint64_t word = lease.load(std::memory_order_relaxed);
    for (;;) {
        if (pinsOf(word) == 0) {
            // Not reachable through this module's API: every unpin matches an earlier
            // pin. Leave the slot alone rather than underflow into its generation.
            return;
        }
        const uint64_t next = word - kPinUnit + kGenUnit;
        if (lease.compare_exchange_weak(
                word, next, std::memory_order_release, std::memory_order_relaxed
            )) {
            return;
        }
    }
}

// What the plugin's ml::Vactrol constructor leaves (0x166d0c): rateScale 1, zero in the
// six members it writes — coefUp, coefDown, coefScale, level, two and y — and, so that
// nothing of an earlier owner stays, in the one it does not: oneOverRate.
Vactrol constructedVactrol()
{
    Vactrol v{};
    v.rateScale = 1.f;
    return v;
}

// A route as it starts: its vactrol as the plugin constructs one, not yet tuned; its
// block zero; and at the first core call of an invocation, its vactrol not yet stepped.
void resetRoute(RouteState& route)
{
    route.vactrol = constructedVactrol();
    for (float& sample : route.block.samples) {
        sample = 0.f;
    }
    route.call = 0;
    route.stepped = false;
}

// A new owner starts from zero: no depth behind it, its routes faded out, their
// vactrols as the plugin constructs them and not yet tuned, no index row, and neither a
// timbre nor an AM meter waiting: the pairs in the slot belong to the oscillator that
// had it.
void resetValues(OscState& slot)
{
    slot.fm = 0.f;
    slot.am = 0.f;
    slot.timbreMod = 0.f;
    slot.index = 0.f;
    resetRoute(slot.amRoute);
    resetRoute(slot.tmRoute);
    slot.vactrolOneOverRate = 0.f;
    slot.tmMeterMin = 0.f;
    slot.tmMeterMax = 0.f;
    slot.tmMeterValid = false;
    slot.amMeterMin = 0.f;
    slot.amMeterMax = 0.f;
    slot.amMeterValid = false;
    for (float& sample : slot.indexRow) {
        sample = 0.f;
    }
}

// Claims `slot` for `osc` from the unpinned lease word `expected`, and takes the new
// owner's first pin in the same exchange. Only the winner of that CAS writes the mirror
// fields and resets the values; the pin it now holds keeps every other thread out until
// it publishes the reset slot by unpinning or disarming. The generation in `desired`
// is one past the word that was seen, so a slot that changed and came back to a zero
// pin count is not mistaken for the candidate that was chosen.
bool claimSlot(OscState& slot, uint64_t expected, const void* osc, uint64_t now)
{
    LeaseWord lease(slot.lease);
    const uint64_t desired = (nextGeneration(expected) << 56) | kPinUnit | ownerBits(osc);
    if (!lease.compare_exchange_strong(
            expected, desired, std::memory_order_acq_rel, std::memory_order_acquire
        )) {
        return false;
    }
    // This thread owns the slot now: it is pinned, and no other thread can claim it.
    slot.osc = osc;
    slot.voiceLease = false;
    SlotStamp(slot.stamp).store(now, std::memory_order_relaxed);
    resetValues(slot);
    return true;
}

// Whether the owner of `slot` was last seen longer than the window before `now`. The
// difference is taken as signed, so a stamp that lies ahead of `now` is never stale.
// A window of 0 means nothing is stale.
bool isStale(OscState& slot, uint64_t now, uint64_t staleTicks)
{
    return staleTicks != 0 &&
           static_cast<int64_t>(now - stampOf(slot)) > static_cast<int64_t>(staleTicks);
}

} // namespace

StatePin::~StatePin()
{
    reset();
}

StatePin::StatePin(StatePin&& other) noexcept : slot_(other.slot_)
{
    other.slot_ = nullptr;
}

StatePin& StatePin::operator=(StatePin&& other) noexcept
{
    if (this != &other) {
        reset();
        slot_ = other.slot_;
        other.slot_ = nullptr;
    }
    return *this;
}

void StatePin::reset() noexcept
{
    if (slot_ != nullptr) {
        unpinSlot(*slot_);
        slot_ = nullptr;
    }
}

StatePin acquireStateAt(OscTable& table, const void* osc, uint64_t now, uint64_t staleTicks)
{
    if (osc == nullptr) {
        return {};
    }
    for (;;) {
        // 1. The oscillator may own a slot already. Pin it: the generation in the word
        //    changes, and the pin keeps every reclaimer out while the stamp is refreshed
        //    and, when the entry is stale, its values are reset.
        bool pinLost = false;
        for (OscState& slot : table.slots) {
            const uint64_t word = leaseOf(slot);
            if (ownerOf(word) != osc) {
                continue;
            }
            const PinOutcome outcome = pinSlot(slot, osc);
            if (outcome == PinOutcome::full) {
                return {};
            }
            if (outcome == PinOutcome::changed) {
                pinLost = true;
                break; // the slot changed owner under the read: scan again
            }
            const bool stale = isStale(slot, now, staleTicks);
            SlotStamp(slot.stamp).store(now, std::memory_order_relaxed);
            if (stale) {
                resetValues(slot);
            }
            return StatePin(&slot);
        }
        if (pinLost) {
            continue;
        }

        // 2. A slot that was never claimed, the first in index order. A zero lease word
        //    is the only form of a free slot; ownership is never cleared again.
        for (OscState& slot : table.slots) {
            const uint64_t word = leaseOf(slot);
            if (word == 0 && claimSlot(slot, word, osc, now)) {
                return StatePin(&slot);
            }
        }

        // 3. An unpinned stale slot, the first in index order. If the chosen slot is
        //    pinned or claimed before the CAS, the CAS fails and the other candidates
        //    are tried; a pinned slot is never taken. The generation makes an unpin
        //    after a refresh a failed CAS, not a fresh slot wrongly taken as stale.
        for (OscState& slot : table.slots) {
            const uint64_t word = leaseOf(slot);
            if (ownerOf(word) == nullptr || pinsOf(word) != 0) {
                continue;
            }
            if (isStale(slot, now, staleTicks) && claimSlot(slot, word, osc, now)) {
                return StatePin(&slot);
            }
        }

        // 4. Every slot is claimed and either pinned or fresh. Take the unpinned one
        //    with the oldest stamp, the lower index of two equal stamps; a pinned slot
        //    is never a candidate. If none is unpinned, every entry is in use: fail
        //    without touching any of them. If the chosen CAS loses, start over.
        OscState* stalest = nullptr;
        uint64_t stalestWord = 0;
        uint64_t oldest = 0;
        for (OscState& slot : table.slots) {
            const uint64_t word = leaseOf(slot);
            if (ownerOf(word) == nullptr || pinsOf(word) != 0) {
                continue;
            }
            const uint64_t stamp = stampOf(slot);
            if (stalest == nullptr || stamp < oldest) {
                stalest = &slot;
                stalestWord = word;
                oldest = stamp;
            }
        }
        if (stalest == nullptr) {
            return {};
        }
        if (claimSlot(*stalest, stalestWord, osc, now)) {
            return StatePin(stalest);
        }
    }
}

StatePin lookupPinnedState(OscTable& table, const void* osc)
{
    if (osc == nullptr) {
        return {};
    }
    for (;;) {
        bool pinLost = false;
        for (OscState& slot : table.slots) {
            const uint64_t word = leaseOf(slot);
            if (ownerOf(word) != osc) {
                continue;
            }
            const PinOutcome outcome = pinSlot(slot, osc);
            if (outcome == PinOutcome::pinned) {
                return StatePin(&slot);
            }
            if (outcome == PinOutcome::full) {
                return {};
            }
            pinLost = true;
            break; // the owner changed under the read: scan again
        }
        if (!pinLost) {
            return {};
        }
    }
}

OscState* acquireVoiceStateAt(OscTable& table, const void* osc, uint64_t now, uint64_t staleTicks)
{
    StatePin pin = acquireStateAt(table, osc, now, staleTicks);
    if (!pin) {
        return nullptr;
    }
    OscState& st = *pin;
    if (st.voiceLease) {
        // An earlier voice call of this oscillator did not reach the terminal hook.
        // Its pin is still on the slot, and the pin just taken is this invocation's:
        // drop the old one so the slot carries exactly one invocation pin, not two.
        unpinSlot(st);
    }
    st.voiceLease = true;
    return pin.disarm(); // the pin now belongs to the invocation, not to this scope
}

void releaseVoiceLease(OscState& st)
{
    if (!st.voiceLease) {
        return;
    }
    st.voiceLease = false;
    unpinSlot(st);
}

OscState* lookupState(OscTable& table, const void* osc)
{
    if (osc == nullptr) {
        return nullptr;
    }
    for (OscState& slot : table.slots) {
        if (ownerOf(leaseOf(slot)) == osc) {
            return &slot;
        }
    }
    return nullptr;
}

OscState& stateForAt(OscTable& table, const void* osc, uint64_t now, uint64_t staleTicks)
{
    for (;;) {
        StatePin pin = acquireStateAt(table, osc, now, staleTicks);
        if (pin) {
            return *pin; // the pin is released as the helper returns; serial callers only
        }
        // Every slot is pinned by live invocations. This serial helper is not on the
        // audio path; yield and try again once an invocation has released its pin.
        std::this_thread::yield();
    }
}

uint64_t staleTicksFromTimebase(uint32_t numer, uint32_t denom)
{
    return 1'000'000'000ull * denom / numer;
}

void initStaleWindow()
{
    mach_timebase_info_data_t timebase{};
    if (mach_timebase_info(&timebase) != KERN_SUCCESS || timebase.numer == 0) {
        // Without a timebase there is no window. The window stays at 0, nothing is stale,
        // and the table keeps 256 entries, taking the one seen longest ago when it is full.
        logLine(
            "state table: the timebase of mach_absolute_time could not be read; no entry is reused"
        );
        return;
    }
    g_staleTicks.store(
        staleTicksFromTimebase(timebase.numer, timebase.denom), std::memory_order_release
    );
}

// The four paths, built at compile time: nothing is initialised on the audio thread.
constexpr ml::Path kPathOscFm = ml::makePath("osc/fm");
constexpr ml::Path kPathOscAm = ml::makePath("osc/am");
constexpr ml::Path kPathOscTimbreMod = ml::makePath("osc/timbre_mod");
constexpr ml::Path kPathOscIndex = ml::makePath("osc/index");

void refreshOscState(const ml::Api& api, OscState& st, const void* synth)
{
    const void* store = static_cast<const unsigned char*>(synth) + b203::kSynthParamStore;
    st.fm = api.realFloatValueAtPath(store, kPathOscFm);
    st.am = api.realFloatValueAtPath(store, kPathOscAm);
    st.timbreMod = api.realFloatValueAtPath(store, kPathOscTimbreMod);
    st.index = api.realFloatValueAtPath(store, kPathOscIndex);
}

bool fmGateCloses(const OscState& st)
{
    return st.fm < 0.5f;
}

float oscillatorOneOverRate(const void* osc)
{
    static_assert(b203::kOscVactrolOneOverRate % alignof(float) == 0);
    return *reinterpret_cast<const float*>(
        static_cast<const unsigned char*>(osc) + b203::kOscVactrolOneOverRate
    );
}

void tuneVactrols(OscState& st, float oneOverRate, const ml::Api& api)
{
    if (!(oneOverRate > 0.f) || !std::isfinite(oneOverRate)) {
        return;
    }
    if (oneOverRate == st.vactrolOneOverRate) {
        return;
    }
    // What AaltoOscillator::setSampleRate does for each of its own: the store, then
    // calcCoeffs. Neither looks at y, so a vactrol keeps the value it stands at.
    st.amRoute.vactrol.oneOverRate = oneOverRate;
    api.vactrolCalcCoeffs(&st.amRoute.vactrol);
    st.tmRoute.vactrol.oneOverRate = oneOverRate;
    api.vactrolCalcCoeffs(&st.tmRoute.vactrol);
    st.vactrolOneOverRate = oneOverRate;
}

const float* gatedInput(OscState& st, const float* rows)
{
    if (rows == nullptr || !fmGateCloses(st)) {
        return rows;
    }
    std::memcpy(st.gatedBlock, rows, sizeof st.gatedBlock);
    float* row = st.gatedBlock + static_cast<size_t>(kRowIndex) * kOscInputRowFloats;
    for (size_t i = 0; i < kOscInputRowFloats; ++i) {
        row[i] = 0.f;
    }
    return st.gatedBlock;
}

void keepIndexRow(OscState& st, const float* rows)
{
    float* const kept = st.indexRow;
    const float* const row =
        rows == nullptr ? nullptr : rows + static_cast<size_t>(kRowIndex) * kOscInputRowFloats;
    for (size_t i = 0; i < kOscInputRowFloats; ++i) {
        kept[i] = row == nullptr ? 0.f : row[i];
    }
    st.amRoute.call = 0;
    st.amRoute.stepped = false;
    st.tmRoute.call = 0;
    st.tmRoute.stepped = false;
    st.amMeterValid = false;
}

} // namespace aalto2mod
