#include "osc_state.hpp"

#include "aalto_build.hpp"
#include "dsp_facts.hpp"
#include "log.hpp"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include <mach/mach_time.h>

namespace aalto2mod {

// The production table, and the window after which an entry of it is stale, in ticks
// of mach_absolute_time(). Both are zero-initialised static storage: every slot starts
// unclaimed, the window starts at 0, which means nothing is stale, and nothing here is
// constructed or initialised at run time. The table is 740 KB: 2 KB of each entry its
// gated block, and 512 bytes the two stepped blocks of its routes.
OscTable g_oscTable;
std::atomic<uint64_t> g_staleTicks{0};

namespace {

// The pointer and the stamp are the two fields of a slot that more than one thread
// touches, and only through these references. The pointer changes by one atomic
// compare-exchange per claim. The stamp is stored by whoever claims a slot or refreshes
// it, and read by any thread judging a slot, all relaxed: no other field is published
// through it, because the values of a slot are its owner's alone.
using SlotPointer = std::atomic_ref<const void*>;
using SlotStamp = std::atomic_ref<uint64_t>;
static_assert(SlotPointer::is_always_lock_free);
static_assert(SlotStamp::is_always_lock_free);

const void* ownerOf(OscState& slot)
{
    return SlotPointer(slot.osc).load(std::memory_order_acquire);
}

uint64_t stampOf(OscState& slot)
{
    return SlotStamp(slot.stamp).load(std::memory_order_relaxed);
}

// One claim: the slot becomes `osc`'s only if its pointer still equals `expected`,
// the value that was seen.
bool claim(OscState& slot, const void* expected, const void* osc)
{
    return SlotPointer(slot.osc).compare_exchange_strong(
        expected, osc, std::memory_order_acq_rel, std::memory_order_acquire
    );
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
// vactrols as the plugin constructs them and not yet tuned, no index row, and no timbre
// meter waiting: the pair in the slot belongs to the oscillator that had it.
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
    for (float& sample : slot.indexRow) {
        sample = 0.f;
    }
}

// One whole claim of `slot` for `osc`: true when the slot is `osc`'s, stamped with
// `now` and reset.
//
// The stamp is stored before the pointer is exchanged. A thread judges a slot by its
// pointer first and its stamp after, so from the moment the new pointer can be read,
// the stamp read with it is the new owner's: no thread judges a slot stale, or the one
// seen longest ago, by the stamp of an owner that has just been replaced, and so takes
// the slot from under its new owner. A stamp stored for an exchange that is then lost
// is harmless: the slot went to a thread that stores its own stamp with it.
bool take(OscState& slot, const void* seen, const void* osc, uint64_t now)
{
    SlotStamp(slot.stamp).store(now, std::memory_order_relaxed);
    if (!claim(slot, seen, osc)) {
        return false;
    }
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

// The slot whose owner is `osc`, or nullptr when there is none.
OscState* ownedBy(OscTable& table, const void* osc)
{
    for (OscState& slot : table.slots) {
        if (ownerOf(slot) == osc) {
            return &slot;
        }
    }
    return nullptr;
}

} // namespace

OscState* lookupState(OscTable& table, const void* osc)
{
    return ownedBy(table, osc);
}

OscState& stateForAt(OscTable& table, const void* osc, uint64_t now, uint64_t staleTicks)
{
    // 1. The oscillator may own a slot already. It keeps it. When the slot is stale, what
    //    is in it belongs to an earlier life of the address, and is reset: the stamp
    //    goes first, so that the slot looks fresh from the earliest moment.
    if (OscState* own = ownedBy(table, osc)) {
        const bool stale = isStale(*own, now, staleTicks);
        SlotStamp(own->stamp).store(now, std::memory_order_relaxed);
        if (stale) {
            resetValues(*own);
        }
        return *own;
    }

    // 2 to 4. Claim one. Every exchange is from the pointer that was seen, so a slot that
    //    changed under the claim is never taken, and a lost exchange tries the next
    //    candidate.
    for (;;) {
        // 2. A slot that was never claimed, the first in index order. Only a slot seen free
        //    is claimed: a claim stamps the slot before the exchange, and a slot that is not
        //    a candidate is not this claim's to stamp.
        for (OscState& slot : table.slots) {
            const void* seen = ownerOf(slot);
            if (seen == nullptr && take(slot, seen, osc, now)) {
                return slot;
            }
        }

        // 3. A stale slot, the first in index order: its owner has not been seen for longer
        //    than the window. The pointer is read before the stamp that judges it, and the
        //    exchange is from that pointer.
        for (OscState& slot : table.slots) {
            const void* seen = ownerOf(slot);
            if (seen != nullptr && isStale(slot, now, staleTicks) && take(slot, seen, osc, now)) {
                return slot;
            }
        }

        // 4. Every slot is claimed and fresh: the one seen longest ago goes, the lower index
        //    of two seen equally long ago. Each slot's pointer is read before its stamp, and
        //    the exchange is from the pointer that was read with the smallest stamp.
        OscState* stalest = nullptr;
        const void* stalestOwner = nullptr;
        uint64_t oldest = 0;
        for (OscState& slot : table.slots) {
            const void* seen = ownerOf(slot);
            if (seen == nullptr) {
                continue; // free after all: the next round claims it at 2
            }
            const uint64_t stamp = stampOf(slot);
            if (stalest == nullptr || stamp < oldest) {
                stalest = &slot;
                stalestOwner = seen;
                oldest = stamp;
            }
        }
        if (stalest != nullptr && take(*stalest, stalestOwner, osc, now)) {
            return *stalest;
        }
        // Lost the exchange: the candidate changed under it. Start over.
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
}

} // namespace aalto2mod
