#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "fake_api.hpp"
#include "osc_state.hpp"

#include "aalto_build.hpp"
#include "dsp_facts.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <thread>

// The state table's tests each use a table of their own and times given as plain
// numbers, so none of them depends on the clock, on the load constructor, or on the
// order the tests run in. Only the reader-hook tests at the end of the file reach the
// production table: each claims an entry for its own oscillator first, as the voice
// hook would, or shows that its oscillator has none. In this binary nothing sets the
// table's window, so an entry there is never stale and never given away.
//
// A route's vactrol is the plugin's own code on the route's mod depth, measured in the
// running plugin on 2026-12-13: a build of this code with a diagnostic dump (never in
// the tree) recorded, once per oscillator invocation, the index row the oscillator was
// given and the two routes' vactrols and stepped blocks. The plugin's own calcCoeffs and
// block form, called by address in the pristine binary, were then run over the recorded
// rows — the depth of the row, the index over 11 held at 0…1, from the invocations in
// which the route stepped, tuned for the recorded rate — and returned what each route's
// vactrol held, bit for bit, in every record: 8,398 invocations of a 3 s render at
// 48 kHz with FM, AM and timbre_mod on and all three switched off at 0.5 s; 4,136 at
// 44.1 kHz and 9,004 at 96 kHz; 3,004 with envelope 2 patched into the mod index; 4,504
// with the knob moved in a held note; and 4,504 in a control with AM and FM switched off
// at different instants. The same replay of the oscillator's own FM vactrol, on the row
// as it stands while FM is on and on zeros after, matched its recorded state in every
// record too. The numbers are in docs/research/aalto-2.0.3-arm64.md, "ml::Vactrol".

namespace {

// What the fake store was asked, and through which pointer. File-scope, because the
// fake has to be a plain function to fit ml::Api's function-pointer entry.
const void* g_seenStore = nullptr;
int g_reads = 0;

// A distinct value per path, keyed on the Path elements: a hash over the segment
// hashes and nothing else, so that no two paths read alike and the value does not
// depend on which path is asked first. 23 bits, so every value is exact in a float.
float valueForPath(const aalto2mod::ml::Path& path)
{
    uint64_t hash = 1469598103934665603ull;
    for (size_t i = 0; i < path.size; ++i) {
        hash = (hash ^ path.elements[i]) * 1099511628211ull;
    }
    return static_cast<float>(hash & 0x7fffffull);
}

float fakeRealFloatValueAtPath(const void* store, aalto2mod::ml::Path path)
{
    g_seenStore = store;
    ++g_reads;
    return valueForPath(path);
}

uint32_t bitsOf(float value)
{
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

} // namespace

TEST(refreshOscState_reads_the_four_paths_from_the_store)
{
    aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    api.realFloatValueAtPath = &fakeRealFloatValueAtPath;
    g_seenStore = nullptr;
    g_reads = 0;

    // The four readings must be four different numbers for the checks below to mean
    // anything: a path asked for the wrong toggle would then read as another value.
    using aalto2mod::ml::makePath;
    const float values[4] = {
        valueForPath(makePath("osc/fm")), valueForPath(makePath("osc/am")),
        valueForPath(makePath("osc/timbre_mod")), valueForPath(makePath("osc/index"))
    };
    for (size_t i = 0; i < 4; ++i) {
        for (size_t j = i + 1; j < 4; ++j) {
            CHECK(values[i] != values[j]);
        }
    }

    // AaltoSynth is only an address here. Its ParameterStore sits at kSynthParamStore.
    alignas(16) unsigned char synthBytes[aalto2mod::b203::kSynthParamStore + 16] = {};
    const void* const synth = synthBytes;
    const void* const osc = synthBytes + aalto2mod::b203::kSynthParamStore + 8;
    aalto2mod::OscState st{osc, 0,   -1.f, -1.f,  -1.f, -1.f, {}, {},
                           0.f, 0.f, 0.f,  false, 0.f, 0.f, false, {},   {},
                           0,   false};

    aalto2mod::refreshOscState(api, st, synth);

    CHECK_EQ(st.fm, values[0]);
    CHECK_EQ(st.am, values[1]);
    CHECK_EQ(st.timbreMod, values[2]);
    CHECK_EQ(st.index, values[3]);

    // Four paths, one store, and the store is the synth's: synth + kSynthParamStore.
    CHECK_EQ(g_reads, 4);
    CHECK_EQ(g_seenStore, static_cast<const void*>(synthBytes + aalto2mod::b203::kSynthParamStore));
    // The owner's pointer is not the refresh's to touch.
    CHECK_EQ(st.osc, osc);
}

// ---- The state table -------------------------------------------------------------------------

namespace {

using aalto2mod::kOscTableSize;
using aalto2mod::lookupState;
using aalto2mod::OscState;
using aalto2mod::OscTable;
using aalto2mod::StatePin;
using aalto2mod::acquireStateAt;
using aalto2mod::acquireVoiceStateAt;
using aalto2mod::lookupPinnedState;
using aalto2mod::releaseVoiceLease;
using aalto2mod::stateForAt;

// The stale window the tests pass, in ticks.
constexpr uint64_t kWindow = 1'000;

// The address of oscillator `i`. The table only compares pointers, so these are never
// dereferenced: each is a different, non-null address.
const void* oscillator(size_t i)
{
    return reinterpret_cast<const void*>(0x1000 + 0x10 * i);
}

// The eight floats of a vactrol, to write and to compare one by one.
float* words(aalto2mod::Vactrol& v)
{
    return reinterpret_cast<float*>(&v);
}

const float* words(const aalto2mod::Vactrol& v)
{
    return reinterpret_cast<const float*>(&v);
}

// What a reset leaves in a route's vactrol: as the plugin's constructor leaves it
// (0x166d0c: rateScale 1, and zero where it writes and where it does not), and so
// tuned for nothing: every rate zero.
bool isConstructed(const aalto2mod::Vactrol& v)
{
    return v.rateScale == 1.f && v.oneOverRate == 0.f && v.coefUp == 0.f && v.coefDown == 0.f &&
           v.coefScale == 0.f && v.level == 0.f && v.two == 0.f && v.y == 0.f;
}

// What a reset leaves in a route: its vactrol as the plugin constructs one, its block
// zeros, and at the first core call of an invocation, its vactrol not yet stepped for it.
bool isFresh(const aalto2mod::RouteState& route)
{
    if (!(route.call == 0 && !route.stepped)) {
        return false;
    }
    return std::all_of(
        route.block.samples, route.block.samples + aalto2mod::kVactrolBlockSamples,
        [](float sample) { return bitsOf(sample) == 0u; }
    );
}

// Whether every value of the entry is as a new owner starts from it: the knob values,
// the index row and the meter at zero, both routes fresh, and the two vactrols as the
// plugin constructs them.
bool isReset(const OscState& entry)
{
    if (!(entry.fm == 0.f && entry.am == 0.f && entry.timbreMod == 0.f && entry.index == 0.f &&
          isConstructed(entry.amRoute.vactrol) && isConstructed(entry.tmRoute.vactrol) &&
          isFresh(entry.amRoute) && isFresh(entry.tmRoute) &&
          entry.vactrolOneOverRate == 0.f && entry.tmMeterMin == 0.f && entry.tmMeterMax == 0.f &&
          !entry.tmMeterValid && entry.amMeterMin == 0.f && entry.amMeterMax == 0.f &&
          !entry.amMeterValid)) {
        return false;
    }
    return std::all_of(
        entry.indexRow, entry.indexRow + aalto2mod::kOscInputRowFloats,
        [](float sample) { return sample == 0.f; }
    );
}

// Gives every value of the entry a number of its own, so that a reset shows on each:
// every word of the vactrols, every sample of the routes' blocks, the rate the vactrols
// are said to be tuned for, every sample of the index row, and the routes' place in an
// invocation.
void writeValues(OscState& entry)
{
    entry.fm = 1.f;
    entry.am = 2.f;
    entry.timbreMod = 3.f;
    entry.index = 4.f;
    for (size_t i = 0; i < 8; ++i) {
        words(entry.amRoute.vactrol)[i] = 0.1f * static_cast<float>(i + 1);
        words(entry.tmRoute.vactrol)[i] = 0.1f * static_cast<float>(i + 9);
    }
    for (size_t i = 0; i < aalto2mod::kVactrolBlockSamples; ++i) {
        entry.amRoute.block.samples[i] = static_cast<float>(i + 1) * 0.0625f;
        entry.tmRoute.block.samples[i] = -static_cast<float>(i + 1) * 0.0625f;
    }
    entry.amRoute.call = 1;
    entry.amRoute.stepped = true;
    entry.tmRoute.call = 1;
    entry.tmRoute.stepped = true;
    entry.vactrolOneOverRate = 1.75f;
    entry.tmMeterMin = 5.f;
    entry.tmMeterMax = 6.f;
    entry.tmMeterValid = true;
    entry.amMeterMin = 0.25f;
    entry.amMeterMax = 0.75f;
    entry.amMeterValid = true;
    for (size_t i = 0; i < aalto2mod::kOscInputRowFloats; ++i) {
        entry.indexRow[i] = static_cast<float>(i + 1) * 0.125f;
    }
}

// Whether the entry still holds what writeValues wrote into it.
bool keepsValues(const OscState& entry)
{
    if (!(entry.fm == 1.f && entry.am == 2.f && entry.timbreMod == 3.f && entry.index == 4.f &&
          entry.vactrolOneOverRate == 1.75f && entry.tmMeterMin == 5.f && entry.tmMeterMax == 6.f &&
          entry.tmMeterValid && entry.amMeterMin == 0.25f && entry.amMeterMax == 0.75f &&
          entry.amMeterValid && entry.amRoute.call == 1 && entry.amRoute.stepped &&
          entry.tmRoute.call == 1 && entry.tmRoute.stepped)) {
        return false;
    }
    for (size_t i = 0; i < 8; ++i) {
        if (words(entry.amRoute.vactrol)[i] != 0.1f * static_cast<float>(i + 1) ||
            words(entry.tmRoute.vactrol)[i] != 0.1f * static_cast<float>(i + 9)) {
            return false;
        }
    }
    for (size_t i = 0; i < aalto2mod::kVactrolBlockSamples; ++i) {
        if (entry.amRoute.block.samples[i] != static_cast<float>(i + 1) * 0.0625f ||
            entry.tmRoute.block.samples[i] != -static_cast<float>(i + 1) * 0.0625f) {
            return false;
        }
    }
    for (size_t i = 0; i < aalto2mod::kOscInputRowFloats; ++i) {
        if (entry.indexRow[i] != static_cast<float>(i + 1) * 0.125f) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST(stateForAt_keeps_256_distinct_oscillators)
{
    CHECK_EQ(kOscTableSize, size_t{256});
    OscTable table{};

    // 256 distinct oscillators: as many distinct entries, each the first free slot in
    // index order, and each starting from zeroed values with its owner's pointer in it.
    for (size_t i = 0; i < kOscTableSize; ++i) {
        OscState& entry = stateForAt(table, oscillator(i), 0, kWindow);
        CHECK_EQ(&entry, &table.slots[i]);
        CHECK_EQ(entry.osc, oscillator(i));
        CHECK(isReset(entry));
    }

    // Asked again, inside the window: the same entry, with whatever the owner wrote.
    writeValues(table.slots[7]);
    OscState& again = stateForAt(table, oscillator(7), 1, kWindow);
    CHECK_EQ(&again, &table.slots[7]);
    CHECK(keepsValues(again));
    // The others are where they were.
    CHECK_EQ(table.slots[6].osc, oscillator(6));
    CHECK_EQ(table.slots[8].osc, oscillator(8));
}

TEST(stateForAt_keeps_an_entry_refreshed_within_the_window)
{
    OscTable table{};
    OscState& entry = stateForAt(table, oscillator(1), 0, kWindow);
    writeValues(entry);

    // At the edge of the window, exactly kWindow after the last refresh, the entry is
    // still its owner's: the same one, values and smoothers as they were left.
    OscState& again = stateForAt(table, oscillator(1), kWindow, kWindow);
    CHECK_EQ(&again, &entry);
    CHECK(keepsValues(again));
}

TEST(stateForAt_resets_an_entry_that_went_stale)
{
    OscTable table{};
    OscState& entry = stateForAt(table, oscillator(1), 0, kWindow);
    writeValues(entry);

    // One tick past the window the owner has not been seen for too long, and the pointer
    // may be a new oscillator's now, at the address of one that was freed. It gets the
    // same slot, with nothing of the previous owner in it: a new instance on a recycled
    // address inherits no crossfade.
    OscState& again = stateForAt(table, oscillator(1), kWindow + 1, kWindow);
    CHECK_EQ(&again, &entry);
    CHECK_EQ(again.osc, oscillator(1));
    CHECK(isReset(again));

    // The refresh starts a new window: asked again inside it, the entry keeps what was
    // written since.
    writeValues(again);
    OscState& once = stateForAt(table, oscillator(1), 2 * kWindow, kWindow);
    CHECK_EQ(&once, &entry);
    CHECK(keepsValues(once));
}

TEST(stateForAt_measures_staleness_from_the_last_refresh)
{
    OscTable table{};
    OscState& entry = stateForAt(table, oscillator(1), 0, kWindow);
    writeValues(entry);

    // Refreshed at t = 0, 900, 1,800, …, 9,000: each refresh comes before the window has
    // passed since the one before, so the entry is never stale however long the owner
    // has been there in all, and nothing of it is reset.
    for (uint64_t now = 900; now <= 9000; now += 900) {
        OscState& again = stateForAt(table, oscillator(1), now, kWindow);
        CHECK_EQ(&again, &entry);
        CHECK(keepsValues(again));
    }
}

TEST(stateForAt_claims_a_free_slot_before_a_stale_one)
{
    OscTable table{};
    OscState& a = stateForAt(table, oscillator(1), 0, kWindow);
    writeValues(a);

    // At t = kWindow + 1 A's slot is stale. B still takes slot 1, which is free, and not
    // slot 0, which is stale and has the lower index.
    OscState& b = stateForAt(table, oscillator(2), kWindow + 1, kWindow);
    CHECK_EQ(&b, &table.slots[1]);
    CHECK_EQ(b.osc, oscillator(2));
    CHECK(isReset(b));

    // A's entry is as it was left: stale, so free to be taken, but touched by no one.
    CHECK_EQ(a.osc, oscillator(1));
    CHECK(keepsValues(a));
}

TEST(stateForAt_prefers_a_stale_slot_over_a_fresh_one)
{
    OscTable table{};

    // Every slot claimed at t = 0 ...
    for (size_t i = 0; i < kOscTableSize; ++i) {
        writeValues(stateForAt(table, oscillator(i), 0, kWindow));
    }
    // ... and all but the first refreshed at t = 600.
    for (size_t i = 1; i < kOscTableSize; ++i) {
        CHECK_EQ(&stateForAt(table, oscillator(i), 600, kWindow), &table.slots[i]);
    }

    // At t = 1,600 the first is stale, 1,600 since its last refresh, and the others are
    // not, 1,000 being the edge of the window. A 257th oscillator takes exactly the
    // stale one's slot, reset for it ...
    OscState& taken = stateForAt(table, oscillator(kOscTableSize), 1600, kWindow);
    CHECK_EQ(&taken, &table.slots[0]);
    CHECK_EQ(taken.osc, oscillator(kOscTableSize));
    CHECK(isReset(taken));
    // ... and the 255 others keep their entries and their values.
    for (size_t i = 1; i < kOscTableSize; ++i) {
        CHECK_EQ(table.slots[i].osc, oscillator(i));
        CHECK(keepsValues(table.slots[i]));
    }
}

TEST(stateForAt_takes_the_stalest_slot_when_all_are_fresh)
{
    OscTable table{};

    // 256 entries with the stamps 1 … 256: nothing is free and nothing is stale.
    for (size_t i = 0; i < kOscTableSize; ++i) {
        OscState& entry = stateForAt(table, oscillator(i), i + 1, kWindow);
        CHECK_EQ(&entry, &table.slots[i]);
    }

    // At t = 257 the 257th oscillator takes the slot stamped 1, the one seen longest
    // ago, and finds it reset ...
    OscState& taken = stateForAt(table, oscillator(kOscTableSize), 257, kWindow);
    CHECK_EQ(&taken, &table.slots[0]);
    CHECK_EQ(taken.osc, oscillator(kOscTableSize));
    CHECK(isReset(taken));
    // ... and no other entry moved.
    for (size_t i = 1; i < kOscTableSize; ++i) {
        CHECK_EQ(table.slots[i].osc, oscillator(i));
    }

    // The displaced oscillator, asking at t = 258, is new to the table; it takes the
    // slot stamped 2.
    OscState& back = stateForAt(table, oscillator(0), 258, kWindow);
    CHECK_EQ(&back, &table.slots[1]);
    CHECK_EQ(back.osc, oscillator(0));
    CHECK(isReset(back));

    // Of two slots seen equally long ago, the one with the lower index goes first. The
    // first two stamps are made equal for it.
    OscTable tied{};
    for (size_t i = 0; i < kOscTableSize; ++i) {
        stateForAt(tied, oscillator(i), i < 2 ? 5 : i + 10, kWindow);
    }
    OscState& first = stateForAt(tied, oscillator(kOscTableSize), 300, kWindow);
    CHECK_EQ(&first, &tied.slots[0]);
    OscState& second = stateForAt(tied, oscillator(0), 301, kWindow);
    CHECK_EQ(&second, &tied.slots[1]);
}

TEST(stateForAt_never_treats_a_zero_window_as_stale)
{
    // A window of 0 means nothing is stale, however far `now` moves: that is the window
    // before the load constructor has set it, and in a unit test that passes none.
    OscTable table{};
    OscState& entry = stateForAt(table, oscillator(1), 0, 0);
    writeValues(entry);
    const uint64_t later = 1ull << 40;
    OscState& again = stateForAt(table, oscillator(1), later, 0);
    CHECK_EQ(&again, &entry);
    CHECK(keepsValues(again));

    // The table full and every entry older than anything: no entry is reset by its age.
    // A new oscillator still gets one, the one seen longest ago, and that one is reset.
    for (size_t i = 2; i <= kOscTableSize; ++i) {
        writeValues(stateForAt(table, oscillator(i), later, 0));
    }
    OscState& taken = stateForAt(table, oscillator(kOscTableSize + 1), later + 1, 0);
    CHECK_EQ(&taken, &table.slots[0]);
    CHECK_EQ(taken.osc, oscillator(kOscTableSize + 1));
    CHECK(isReset(taken));
    for (size_t i = 1; i < kOscTableSize; ++i) {
        CHECK(keepsValues(table.slots[i]));
    }
}

TEST(lookupState_changes_nothing)
{
    OscTable table{};

    // Four claims, 10 ticks apart. At t = 1,031 all four entries are past the window.
    for (size_t i = 0; i < 4; ++i) {
        writeValues(stateForAt(table, oscillator(i), 10 * i, kWindow));
    }
    const uint64_t now = 30 + kWindow + 1;
    const OscTable before = table; // the whole table, byte for byte

    // A known pointer has its entry ...
    for (size_t i = 0; i < 4; ++i) {
        CHECK_EQ(lookupState(table, oscillator(i)), &table.slots[i]);
    }
    // ... and an unknown one has none.
    CHECK_EQ(lookupState(table, oscillator(4)), nullptr);

    // The table is as it was: the pointer, the stamp and the values of every slot.
    CHECK(std::memcmp(&before, &table, sizeof table) == 0);

    // An entry that was stale is stale still. Asked for past the window, it is reset.
    OscState& again = stateForAt(table, oscillator(0), now, kWindow);
    CHECK_EQ(&again, &table.slots[0]);
    CHECK(isReset(again));
}

// ---- Pins: lifetime under concurrent claims ---------------------------------------------------

TEST(state_pins_protect_an_entry_from_stale_reclaim)
{
    OscTable table{};
    const void* const a = oscillator(1);
    StatePin aPin = acquireStateAt(table, a, 0, kWindow);
    CHECK(aPin);
    CHECK_EQ(&*aPin, &table.slots[0]);
    writeValues(*aPin);

    // At t = kWindow + 1 A's stamp is stale, but its pin is held. B must leave the
    // stale slot alone and take the free one ...
    StatePin bPin = acquireStateAt(table, oscillator(2), kWindow + 1, kWindow);
    CHECK(bPin);
    CHECK_EQ(&*bPin, &table.slots[1]);
    CHECK_EQ(table.slots[1].osc, oscillator(2));
    CHECK(isReset(*bPin));
    writeValues(*bPin);
    // ... and A's values and owner are as they were.
    CHECK_EQ(&*aPin, &table.slots[0]);
    CHECK_EQ(table.slots[0].osc, a);
    CHECK(keepsValues(*aPin));

    // A second pin by lookupPinnedState also changes nothing.
    {
        StatePin lookup = lookupPinnedState(table, a);
        CHECK(lookup);
        CHECK_EQ(&*lookup, &*aPin);
        CHECK(keepsValues(*lookup));
    }
    CHECK(keepsValues(*aPin));

    // Fill the rest of the table with fresh entries, so no free slot is left.
    for (size_t i = 2; i < kOscTableSize; ++i) {
        StatePin fill = acquireStateAt(table, oscillator(1000 + i), kWindow + 1, kWindow);
        CHECK(fill);
        CHECK_EQ(&*fill, &table.slots[i]);
    }

    // Once A's pin is released its stale slot is the first candidate again, and a new
    // oscillator takes and resets it, while B's fresh entry is untouched.
    aPin.reset();
    StatePin cPin = acquireStateAt(table, oscillator(3), kWindow + 2, kWindow);
    CHECK(cPin);
    CHECK_EQ(&*cPin, &table.slots[0]);
    CHECK_EQ(table.slots[0].osc, oscillator(3));
    CHECK(isReset(*cPin));
    CHECK_EQ(table.slots[1].osc, oscillator(2));
    CHECK(keepsValues(*bPin));
}

TEST(state_pins_are_never_chosen_by_the_oldest_entry_rule)
{
    OscTable table{};

    // Fill every slot with fresh stamps, the first one pinned and holding values.
    StatePin oldest = acquireStateAt(table, oscillator(0), 1, kWindow);
    CHECK(oldest);
    CHECK_EQ(&*oldest, &table.slots[0]);
    writeValues(*oldest);
    for (size_t i = 1; i < kOscTableSize; ++i) {
        StatePin pin = acquireStateAt(table, oscillator(i), i + 1, kWindow);
        CHECK(pin);
        CHECK_EQ(&*pin, &table.slots[i]);
    }

    // At t = 300 every entry is fresh: the oldest is slot 0 at stamp 1, but it is pinned,
    // so the new oscillator takes slot 1 at stamp 2 instead and slot 0 keeps its values.
    StatePin newcomer = acquireStateAt(table, oscillator(kOscTableSize), 300, kWindow);
    CHECK(newcomer);
    CHECK_EQ(&*newcomer, &table.slots[1]);
    CHECK_EQ(table.slots[1].osc, oscillator(kOscTableSize));
    CHECK(isReset(*newcomer));
    CHECK_EQ(&*oldest, &table.slots[0]);
    CHECK_EQ(table.slots[0].osc, oscillator(0));
    CHECK(keepsValues(*oldest));

    // Released, slot 0 is the oldest unpinned entry again and goes to the next newcomer.
    oldest.reset();
    StatePin after = acquireStateAt(table, oscillator(kOscTableSize + 1), 300, kWindow);
    CHECK(after);
    CHECK_EQ(&*after, &table.slots[0]);
    CHECK_EQ(table.slots[0].osc, oscillator(kOscTableSize + 1));
    CHECK(isReset(*after));
}

TEST(voice_invocation_leases_are_reused_and_released_once)
{
    OscTable table{};
    const void* const a = oscillator(0);
    OscState* const first = acquireVoiceStateAt(table, a, 1, kWindow);
    CHECK(first != nullptr);
    CHECK_EQ(first, &table.slots[0]);
    CHECK(first->voiceLease);
    writeValues(*first);

    // A second voice call for the same oscillator without the terminal hook (as when
    // only the voice hook is installed) keeps the entry and reuses its one invocation
    // pin, rather than accumulating pins or resetting the running routes.
    OscState* const second = acquireVoiceStateAt(table, a, 2, kWindow);
    CHECK_EQ(second, first);
    CHECK(second->voiceLease);
    CHECK(keepsValues(*second));

    // Fill all other slots; A's slot has the oldest stamp, 1, and only its one lease pin.
    for (size_t i = 1; i < kOscTableSize; ++i) {
        StatePin pin = acquireStateAt(table, oscillator(i), i + 3, kWindow);
        CHECK(pin);
        CHECK_EQ(&*pin, &table.slots[i]);
    }

    // Releasing once must release the only pin, and releasing again is a no-op.
    releaseVoiceLease(*second);
    CHECK(!second->voiceLease);
    releaseVoiceLease(*second);
    CHECK(!second->voiceLease);

    // All slots are fresh and unpinned, so the oldest entry, slot 0, is reclaimed now.
    StatePin next = acquireStateAt(table, oscillator(kOscTableSize), 300, kWindow);
    CHECK(next);
    CHECK_EQ(&*next, &table.slots[0]);
    CHECK_EQ(table.slots[0].osc, oscillator(kOscTableSize));
    CHECK(isReset(*next));
}

TEST(state_pins_hold_while_another_thread_recycles_the_table)
{
    // 512 oscillator addresses for a table of 256: a second thread keeps claiming them
    // and so keeps forcing LRU reclamation, while this thread holds one entry pinned
    // with values of its own. No acquisition may hand out the pinned slot, and no
    // values of a pinned entry may change under another acquisition's reset.
    constexpr size_t kAddresses = 512;
    struct alignas(16) Address {
        unsigned char bytes[16];
    };
    static Address addresses[kAddresses] = {};
    OscTable table{};
    const void* const pinnedOsc = &addresses[0];
    StatePin held = acquireStateAt(table, pinnedOsc, 0, kWindow);
    CHECK(held);
    CHECK_EQ(&*held, &table.slots[0]);
    writeValues(*held);

    std::atomic<unsigned> failures{0};
    std::thread churn([&] {
        for (size_t round = 1; round <= 12000; ++round) {
            const void* const osc = &addresses[1 + (round % (kAddresses - 1))];
            StatePin pin = acquireStateAt(table, osc, round, kWindow);
            if (!pin || &*pin == &*held || pin->osc != osc) {
                ++failures;
                continue;
            }
            const float stamp = static_cast<float>(round & 0xffffu);
            pin->fm = stamp;
            pin->vactrolOneOverRate = stamp;
            std::this_thread::yield();
            if (pin->fm != stamp || pin->vactrolOneOverRate != stamp || pin->osc != osc) {
                ++failures;
            }
        }
    });

    for (int i = 0; i < 4000; ++i) {
        if (!keepsValues(*held) || held->osc != pinnedOsc) {
            ++failures;
        }
        std::this_thread::yield();
    }
    churn.join();

    CHECK_EQ(failures.load(), 0u);
    CHECK_EQ(&*held, &table.slots[0]);
    CHECK_EQ(table.slots[0].osc, pinnedOsc);
    CHECK(keepsValues(*held));
}

TEST(staleTicksFromTimebase_turns_one_second_into_ticks)
{
    // One tick is numer/denom nanoseconds. This machine's clock, at 24 MHz, has the
    // timebase 125/3.
    CHECK_EQ(aalto2mod::staleTicksFromTimebase(125, 3), 24'000'000ull);
    CHECK_EQ(aalto2mod::staleTicksFromTimebase(1, 1), 1'000'000'000ull);
}

// ---- The FM gate -----------------------------------------------------------------------------

namespace {

// The oscillator's input block as processVoice lays it out: eight rows of 64 floats.
constexpr size_t kFloatsPerRow = aalto2mod::b203::kVoiceRowStride / sizeof(float);
constexpr size_t kBlockRows = 8;
constexpr size_t kBlockFloats = kBlockRows * kFloatsPerRow;
constexpr size_t kIndexRow = static_cast<size_t>(aalto2mod::kRowIndex);
static_assert(kFloatsPerRow == 64);
static_assert(aalto2mod::kRowIndex == 3);

// The first float where the two ranges of `count` floats differ, bit for bit, or
// `count` when they are identical. Float comparison is not enough here: -0.0 == 0.0.
size_t firstDifference(const float* a, const float* b, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) {
            return i;
        }
    }
    return count;
}

// Every float of the block a different, exactly representable, non-zero number: a
// float the gate leaves alone can never pass for one it zeroed, nor for its neighbour.
float patternAt(size_t i)
{
    return static_cast<float>(i + 1) * 0.25f;
}

const int kOsc = 0; // an address for the entry's owner; the gate never looks at it

// An entry at the full index knob, `fm` as given and the other two toggles on: the
// case where the gate has something to do, and where it must leave everything alone.
// Its vactrols are zero, tuned for nothing: the gate never looks at them.
aalto2mod::OscState stateWithFm(float fm)
{
    return aalto2mod::OscState{&kOsc, 0, fm,  1.f, 1.f, aalto2mod::kIndexFullScale,
                               {},    {}, 0.f, 0.f, 0.f, false, 0.f, 0.f,
                               false, {}, {}, 0,   false};
}

constexpr float kZeros[kFloatsPerRow] = {}; // +0.0, bit for bit

// Whether `handed` is `stock` with its index row zeroed: every float outside the index
// row bit-identical to the stock block's, every float of the index row exactly +0.0.
// It says nothing about where `handed` is: the stock block zeroed in place passes too.
bool isGatedCopyOf(const float* handed, const float* stock)
{
    const size_t indexStart = kIndexRow * kFloatsPerRow;
    const size_t afterIndex = (kIndexRow + 1) * kFloatsPerRow;
    return firstDifference(handed, stock, indexStart) == indexStart &&
           firstDifference(handed + indexStart, kZeros, kFloatsPerRow) == kFloatsPerRow &&
           firstDifference(handed + afterIndex, stock + afterIndex, kBlockFloats - afterIndex) ==
               kBlockFloats - afterIndex;
}

} // namespace

TEST(fmGateCloses_only_when_fm_is_off)
{
    // Below half the toggle is off, and the gate closes.
    CHECK(aalto2mod::fmGateCloses(stateWithFm(0.f)));
    CHECK(aalto2mod::fmGateCloses(stateWithFm(0.49f)));
    // From half on the toggle is on, and the gate stays open.
    CHECK(!aalto2mod::fmGateCloses(stateWithFm(0.5f)));
    CHECK(!aalto2mod::fmGateCloses(stateWithFm(1.f)));

    // Nothing else has a say. Every combination of the other three values, at each of
    // the four fm settings above, reads the same as the four lines above do.
    for (float am : {0.f, 0.5f, 1.f}) {
        for (float timbreMod : {0.f, 0.5f, 1.f}) {
            for (float index : {0.f, 5.5f, aalto2mod::kIndexFullScale}) {
                const auto state = [&](float fm) {
                    return aalto2mod::OscState{&kOsc, 0, fm,  am,    timbreMod, index, {}, {},
                                               0.f,   0.f, 0.f, false, 0.f, 0.f, false,
                                               {},    {},  0,   false};
                };
                CHECK(aalto2mod::fmGateCloses(state(0.f)));
                CHECK(aalto2mod::fmGateCloses(state(0.49f)));
                CHECK(!aalto2mod::fmGateCloses(state(0.5f)));
                CHECK(!aalto2mod::fmGateCloses(state(1.f)));
            }
        }
    }
}

TEST(gatedInput_leaves_the_stock_block_as_it_was_while_fm_is_off)
{
    // The block is the plugin's own, on processVoice's stack: the same block that its
    // modulation meter reads after the oscillator call. Whatever the gate hands the
    // oscillator, this block stays as processVoice laid it out, the index row included.
    alignas(16) float block[kBlockFloats];
    alignas(16) float before[kBlockFloats];
    for (size_t i = 0; i < kBlockFloats; ++i) {
        block[i] = patternAt(i);
    }
    std::memcpy(before, block, sizeof before);

    for (float fm : {0.f, 0.49f}) {
        aalto2mod::OscState st = stateWithFm(fm);
        (void)aalto2mod::gatedInput(st, block);
        CHECK_EQ(firstDifference(block, before, kBlockFloats), kBlockFloats);
    }

    // A null block comes back as it is, closed or open.
    aalto2mod::OscState off = stateWithFm(0.f);
    aalto2mod::OscState on = stateWithFm(1.f);
    CHECK_EQ(aalto2mod::gatedInput(off, nullptr), static_cast<const float*>(nullptr));
    CHECK_EQ(aalto2mod::gatedInput(on, nullptr), static_cast<const float*>(nullptr));
}

TEST(gatedInput_hands_over_a_gated_copy_while_fm_is_off)
{
    alignas(16) float block[kBlockFloats];
    for (size_t i = 0; i < kBlockFloats; ++i) {
        block[i] = patternAt(i);
    }

    // Below half the toggle is off: the oscillator is called with another block, which
    // is this one with the index knob's row at zero and nothing else changed.
    for (float fm : {0.f, 0.49f}) {
        aalto2mod::OscState st = stateWithFm(fm);
        const float* const handed = aalto2mod::gatedInput(st, block);
        CHECK(handed != block);
        CHECK(isGatedCopyOf(handed, block));
    }
}

TEST(gatedInput_hands_over_the_stock_block_itself_while_fm_is_on)
{
    alignas(16) float block[kBlockFloats];
    alignas(16) float before[kBlockFloats];
    for (size_t i = 0; i < kBlockFloats; ++i) {
        block[i] = patternAt(i);
    }
    std::memcpy(before, block, sizeof before);

    // From half on the toggle is on: the stock behavior, down to the block the oscillator
    // is called with. Nothing is copied, for the stock block is the one it reads.
    for (float fm : {0.5f, 1.f}) {
        aalto2mod::OscState st = stateWithFm(fm);
        const float* const handed = aalto2mod::gatedInput(st, block);
        CHECK_EQ(handed, static_cast<const float*>(block));
        CHECK_EQ(firstDifference(block, before, kBlockFloats), kBlockFloats);
    }
}

TEST(gatedInput_copies_the_block_anew_on_every_call)
{
    alignas(16) float block[kBlockFloats];
    aalto2mod::OscState st = stateWithFm(0.f);

    // processVoice fills every row anew before each call, so each copy has to be of the
    // block as it stands. One block, then another, in rows outside the index row too.
    const auto fillWith = [&](float scale) {
        for (size_t i = 0; i < kBlockFloats; ++i) {
            block[i] = patternAt(i) * scale;
        }
    };
    fillWith(1.f);
    const float* const handed = aalto2mod::gatedInput(st, block);
    CHECK(handed != block);
    CHECK(isGatedCopyOf(handed, block));

    fillWith(-3.f);
    const float* const again = aalto2mod::gatedInput(st, block);
    CHECK(isGatedCopyOf(again, block));

    // The toggle on in between, with the stock block handed over, changes nothing about
    // that: the next closed gate copies the block as it stands then.
    st.fm = 1.f;
    CHECK_EQ(aalto2mod::gatedInput(st, block), static_cast<const float*>(block));
    st.fm = 0.f;
    fillWith(7.f);
    CHECK(isGatedCopyOf(aalto2mod::gatedInput(st, block), block));
}

TEST(gatedInput_gives_every_oscillator_a_copy_of_its_own)
{
    // Voices are processed several at a time, on parallel threads in some hosts, and a
    // copy lives until its oscillator call returns. So no two oscillators may share one.
    alignas(16) float blockA[kBlockFloats];
    alignas(16) float blockB[kBlockFloats];
    for (size_t i = 0; i < kBlockFloats; ++i) {
        blockA[i] = patternAt(i);
        blockB[i] = -patternAt(i);
    }
    aalto2mod::OscState a = stateWithFm(0.f);
    aalto2mod::OscState b = stateWithFm(0.f);

    const float* const handedA = aalto2mod::gatedInput(a, blockA);
    const float* const handedB = aalto2mod::gatedInput(b, blockB);

    CHECK(handedA != static_cast<const float*>(blockA));
    CHECK(handedB != static_cast<const float*>(blockB));
    CHECK(handedA != handedB);
    // Gating the second oscillator left the first one's copy as it was ...
    CHECK(isGatedCopyOf(handedA, blockA));
    // ... and the second has its own block's values.
    CHECK(isGatedCopyOf(handedB, blockB));
}

TEST(gatedInput_returns_a_copy_the_oscillator_can_load)
{
    // The oscillator reads its input block sixteen bytes at a time, from one pointer
    // (aalto_build.hpp, kVoiceOscRows), so the copy must be aligned as the stock block
    // is or those loads fault. Checked on entries side by side, as they sit in a table:
    // a single one could fall on a sixteen-byte boundary by luck.
    alignas(16) float block[kBlockFloats];
    aalto2mod::OscState entries[3] = {};
    for (aalto2mod::OscState& st : entries) {
        st = stateWithFm(0.f);
        const float* const handed = aalto2mod::gatedInput(st, block);
        CHECK(handed != static_cast<const float*>(block));
        CHECK_EQ(reinterpret_cast<uintptr_t>(handed) % 16, uintptr_t{0});
    }
}

// ---- The index row the routes take their depth from --------------------------------------------

namespace {

// The fake table, built once: what the stubs hand the hooks is the plugin's own.
const aalto2mod::ml::Api& api()
{
    static const aalto2mod::ml::Api table = aalto2mod::ml::fakeApi();
    return table;
}

// A 48 kHz host, the rate the offline harness runs at by default.
constexpr float kHostRate = 48000.f;

constexpr float kFull = aalto2mod::kIndexFullScale;

// The host samples of one core call: half of the index row.
constexpr size_t kHalfRow = static_cast<size_t>(aalto2mod::kHostSamplesPerCoreCall);
static_assert(2 * kHalfRow == kFloatsPerRow);

// The entry's index row standing at `index`, real units, from sample to sample: what
// the voice hook keeps when nothing is patched into the knob. The hook tests set it by
// hand, as they set the toggle.
void setIndexRow(aalto2mod::OscState& st, float index)
{
    for (float& sample : st.indexRow) {
        sample = index;
    }
}

// The index row of an envelope arriving: rising from zero, past the knob's end, to
// nearly 40 at its last sample. A reading the knob cannot give, as a cord at its full
// amount gives (harness_cli.py).
void fillEnvelope(float* row)
{
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        row[i] = 40.f * static_cast<float>(i + 1) / static_cast<float>(kFloatsPerRow + 1);
    }
}

// Whether the entry's index row is `row`, its kFloatsPerRow floats, bit for bit.
bool keepsIndexRow(const aalto2mod::OscState& st, const float* row)
{
    return firstDifference(st.indexRow, row, kFloatsPerRow) == kFloatsPerRow;
}

// The least and the greatest sample of a block.
void extremesOf(const float* block, float& least, float& greatest)
{
    least = block[0];
    greatest = block[0];
    for (size_t i = 1; i < kFloatsPerRow; ++i) {
        if (block[i] < least) {
            least = block[i];
        }
        if (block[i] > greatest) {
            greatest = block[i];
        }
    }
}

// What the fake store reads for the four paths the voice hook asks: osc/fm, osc/am,
// osc/timbre_mod and osc/index.
struct Readings {
    float fm, am, timbreMod, index;
};
Readings g_readings{};

float readStore(const void* store, aalto2mod::ml::Path path)
{
    g_seenStore = store;
    const float* const values[4] = {
        &g_readings.fm, &g_readings.am, &g_readings.timbreMod, &g_readings.index
    };
    using aalto2mod::ml::makePath;
    const aalto2mod::ml::Path paths[4] = {
        makePath("osc/fm"), makePath("osc/am"), makePath("osc/timbre_mod"), makePath("osc/index")
    };
    for (size_t i = 0; i < 4; ++i) {
        if (path.size == paths[i].size &&
            std::memcmp(path.elements, paths[i].elements, path.size * sizeof(uint64_t)) == 0) {
            return *values[i];
        }
    }
    return 0.f;
}

// What the voice hook does to both routes at the start of every oscillator invocation,
// besides keeping the row (keepIndexRow): each back at its first core call, its vactrol
// not yet stepped for the invocation. The hook tests that set the row by hand call this
// before the invocation's core calls.
void startInvocation(aalto2mod::OscState& st)
{
    st.amRoute.call = 0;
    st.amRoute.stepped = false;
    st.tmRoute.call = 0;
    st.tmRoute.stepped = false;
}

} // namespace

TEST(keepIndexRow_keeps_the_patched_row_and_starts_the_routes_over)
{
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = aalto2mod::stateFor(osc);
    CHECK(isReset(st));

    // The plugin's block as processVoice lays it out, every float its own, and on its
    // index row the envelope.
    alignas(16) float rows[kBlockFloats];
    for (size_t i = 0; i < kBlockFloats; ++i) {
        rows[i] = patternAt(i);
    }
    fillEnvelope(rows + kIndexRow * kFloatsPerRow);
    alignas(16) float before[kBlockFloats];
    std::memcpy(before, rows, sizeof before);

    // Both routes are at the second core call of an invocation, their vactrols stepped
    // for it, as they are after its first. The row is kept, all of it and only it, and
    // both routes start over.
    st.amRoute.call = 1;
    st.tmRoute.call = 1;
    st.amRoute.stepped = true;
    st.tmRoute.stepped = true;
    st.amMeterMin = 0.1f;
    st.amMeterMax = 0.9f;
    st.amMeterValid = true;
    aalto2mod::keepIndexRow(st, rows);
    CHECK(keepsIndexRow(st, rows + kIndexRow * kFloatsPerRow));
    CHECK_EQ(st.amRoute.call, 0);
    CHECK_EQ(st.tmRoute.call, 0);
    CHECK(!st.amRoute.stepped);
    CHECK(!st.tmRoute.stepped);
    // The AM meter of the invocation before is cleared; the pair itself is left as it
    // was, waiting only to be overwritten by the new invocation's fold.
    CHECK(!st.amMeterValid);
    CHECK_EQ(st.amMeterMin, 0.1f);
    CHECK_EQ(st.amMeterMax, 0.9f);
    // Nothing else of the entry was touched, and the plugin's block is its own.
    CHECK_EQ(st.osc, osc);
    CHECK_EQ(st.index, 0.f);
    CHECK_EQ(st.amRoute.vactrol.y, 0.f);
    CHECK_EQ(std::memcmp(rows, before, sizeof rows), 0);

    // Without a block the row is empty: nothing for a route to modulate at.
    aalto2mod::keepIndexRow(st, nullptr);
    CHECK(keepsIndexRow(st, kZeros));
    CHECK_EQ(std::memcmp(rows, before, sizeof rows), 0);
}

// The patch the timbre dial stood still for: FM off, the mod index knob at zero and an
// envelope patched into the mod index. The gate hands the oscillator a copy with the
// index row at zero, and the routes are given the row as the plugin laid it out.
TEST(the_voice_hook_keeps_the_index_row_for_the_routes_with_the_gate_closed)
{
    // What the store reads: osc/fm, osc/am, osc/timbre_mod and osc/index.
    g_readings = Readings{0.f, 1.f, 1.f, 0.f};
    aalto2mod::ml::Api fake = api();
    fake.realFloatValueAtPath = &readStore;
    // AaltoSynth is only an address. Its ParameterStore sits at kSynthParamStore.
    alignas(16) unsigned char synthBytes[aalto2mod::b203::kSynthParamStore + 16] = {};
    // The oscillator, with the rate the plugin stores at +0xe4 when it is given 48 kHz.
    alignas(
        16
    ) static unsigned char oscStorage[aalto2mod::b203::kOscVactrolOneOverRate + sizeof(float)] = {};
    const void* const osc = oscStorage;
    const float rate = 1.f / kHostRate;
    std::memcpy(oscStorage + aalto2mod::b203::kOscVactrolOneOverRate, &rate, sizeof rate);

    // The plugin's block: its index row the envelope, the rest the pattern.
    alignas(16) float rows[kBlockFloats];
    for (size_t i = 0; i < kBlockFloats; ++i) {
        rows[i] = patternAt(i);
    }
    fillEnvelope(rows + kIndexRow * kFloatsPerRow);

    const float* const block = aalto2mod::onVoiceOscillator(osc, synthBytes, rows, fake);

    // The gate is closed: the oscillator is handed a gated copy of the block, and the
    // plugin's own block is as it was laid out ...
    CHECK(block != rows);
    CHECK(isGatedCopyOf(block, rows));
    // ... while the entry keeps the row for the routes, and has the knob values and the
    // vactrol rates the voice hook reads and tunes: the oscillator's own rate, the
    // host's.
    const aalto2mod::OscState* const found = aalto2mod::lookupState(osc);
    CHECK(found != nullptr);
    const aalto2mod::OscState& st = *found;
    CHECK(keepsIndexRow(st, rows + kIndexRow * kFloatsPerRow));
    CHECK_EQ(st.fm, 0.f);
    CHECK_EQ(st.am, 1.f);
    CHECK_EQ(st.timbreMod, 1.f);
    CHECK_EQ(st.index, 0.f); // the knob itself, at zero
    CHECK_EQ(st.vactrolOneOverRate, 1.f / kHostRate);
    CHECK_EQ(st.amRoute.call, 0);
    CHECK_EQ(st.tmRoute.call, 0);
    CHECK(!st.amRoute.stepped);
    CHECK(!st.tmRoute.stepped);

    // So both routes run in the core calls that follow, over a row the knob says nothing
    // about. The carrier and the timbre as the core wrote them, and the modulator.
    alignas(16) float carrier[kFloatsPerRow];
    alignas(16) float timbre[kFloatsPerRow];
    alignas(16) float before[kFloatsPerRow];
    alignas(16) float mod[kFloatsPerRow];
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        carrier[i] = patternAt(i) / 64.f;
        timbre[i] = patternAt(i) / 64.f;
        mod[i] = static_cast<float>(i) / 32.f - 1.f;
    }
    std::memcpy(before, carrier, sizeof before);
    aalto2mod::afterCore(carrier, nullptr, mod, nullptr, osc, api());
    CHECK(firstDifference(carrier, before, kFloatsPerRow) < kFloatsPerRow);
    std::memcpy(before, timbre, sizeof before);
    aalto2mod::timbreMod(timbre, mod, osc, api());
    CHECK(firstDifference(timbre, before, kFloatsPerRow) < kFloatsPerRow);
    // The timbre route measured what it wrote: the dial has a pair to show.
    CHECK(st.tmMeterValid);

    // That was the first core call of the invocation for each route: each drew on the
    // first half of the row, where the envelope is still small, stepped its vactrol over
    // the whole row for the invocation, and counts on to the second, which draws on the
    // second half, where the row is past the knob's end. Each route counts its own.
    CHECK_EQ(st.amRoute.call, 1);
    CHECK_EQ(st.tmRoute.call, 1);
    CHECK(st.amRoute.stepped);
    CHECK(st.tmRoute.stepped);
    // The vactrols took the row all of it at once, read as the route's depth: each
    // stands where the row's last sample has taken it, near the full depth of 1 since
    // most of the row is past the full knob, and the block's last sample is that value.
    CHECK(st.amRoute.vactrol.y > 0.99f);
    CHECK(st.tmRoute.vactrol.y > 0.99f);
    CHECK(st.amRoute.vactrol.y <= 1.f);
    CHECK(st.tmRoute.vactrol.y <= 1.f);
    CHECK_EQ(st.amRoute.block.samples[kFloatsPerRow - 1], st.amRoute.vactrol.y);
}

// ---- The routes' vactrols --------------------------------------------------------------------

namespace {

// The fake calcCoeffs, counted: tuneVactrols is to call it twice for a rate and never
// again while the rate is the same.
int g_calcCoeffsCalls = 0;

void countingCalcCoeffs(void* self)
{
    ++g_calcCoeffsCalls;
    aalto2mod::ml::fakeVactrolCalcCoeffs(self);
}

// One step of the plugin's vactrol in double, by the rates of the float vactrol `v`:
// the reference the float code is held to (dsp_tests.cpp has the same one).
double steppedOnce(double y, double target, const aalto2mod::Vactrol& v)
{
    const double distance = target - y;
    const double dir = distance < 0.0 ? -1.0 : 1.0;
    const double dark =
        std::clamp((static_cast<double>(v.level) - y) * static_cast<double>(v.two), 0.0, 1.0);
    const double fall =
        static_cast<double>(v.coefDown) * (1.0 - dark) + static_cast<double>(v.coefScale) * dark;
    const double k = 0.5 * ((1.0 - dir) * fall + static_cast<double>(v.coefUp) * (dir + 1.0));
    return k * distance + y;
}

// The entry of `osc` in the production table, claimed as the voice hook claims it and
// tuned as the voice hook then tunes it, for a 48 kHz host. The route hooks find the
// entry by pointer afterwards.
aalto2mod::OscState& claimedAndTuned(const void* osc)
{
    aalto2mod::OscState& st = aalto2mod::stateFor(osc);
    aalto2mod::tuneVactrols(st, 1.f / kHostRate, api());
    return st;
}

} // namespace

// AaltoOscillator::setSampleRate stores 1 over the sample rate it was given at +0xe4 of
// the oscillator, the oneOverRate of its first vactrol, and calls calcCoeffs
// (`str s10, [x19, #0xe4]` at 0x176484); AaltoSynth::setSampleRate gives it the host's
// (`fmov s0, s8` at 0x1e3d0). The mod reads its rate from that store.
TEST(oscillatorOneOverRate_reads_the_plugins_own_store)
{
    CHECK_EQ(aalto2mod::b203::kOscVactrolOneOverRate, 0xe4u);
    static_assert(aalto2mod::b203::kOscVactrolOneOverRate % alignof(float) == 0);

    alignas(16) unsigned char osc[aalto2mod::b203::kOscVactrolOneOverRate + sizeof(float)] = {};
    CHECK_EQ(aalto2mod::oscillatorOneOverRate(osc), 0.f); // nothing stored yet
    const float stored = 1.f / 44100.f;
    std::memcpy(osc + 0xe4, &stored, sizeof stored);
    CHECK_EQ(aalto2mod::oscillatorOneOverRate(osc), stored);
}

TEST(tuneVactrols_tunes_both_vactrols_for_the_host_rate)
{
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = aalto2mod::stateFor(osc);
    aalto2mod::ml::Api counting = api();
    counting.vactrolCalcCoeffs = &countingCalcCoeffs;

    // A new entry is as the plugin constructs its vactrols, tuned for nothing.
    CHECK(isReset(st));

    // A rate that is not a finite positive number tunes nothing: none yet, below zero,
    // not a number, infinite.
    g_calcCoeffsCalls = 0;
    for (
        float none :
        {0.f, -1.f, std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}
    ) {
        aalto2mod::tuneVactrols(st, none, counting);
        CHECK(isReset(st));
    }
    CHECK_EQ(g_calcCoeffsCalls, 0);

    // Tuned for a 48 kHz host, as the oscillator's own are: oneOverRate is the rate the
    // plugin stored at +0xe4, and nothing else. What the plugin's calcCoeffs makes of
    // that is what it made in its pristine binary: the numbers of dsp_tests.cpp, "the
    // fake tunes a vactrol as the plugin does".
    aalto2mod::tuneVactrols(st, 1.f / kHostRate, counting);
    CHECK_EQ(g_calcCoeffsCalls, 2);
    CHECK_EQ(st.vactrolOneOverRate, 1.f / kHostRate);
    for (const aalto2mod::Vactrol& v : {st.amRoute.vactrol, st.tmRoute.vactrol}) {
        CHECK_EQ(v.rateScale, 1.f);
        CHECK_EQ(v.oneOverRate, 2.08333331e-05f);
        CHECK_NEAR(v.coefUp, 0.104528464f, 1e-9f);
        CHECK_NEAR(v.coefDown, 0.00199466082f, 1e-12f);
        CHECK_NEAR(v.coefScale, 1.99466213e-05f, 1e-13f);
        CHECK_EQ(v.level, 0.5f);
        CHECK_EQ(v.two, 2.f);
        CHECK_EQ(v.y, 0.f);
    }
    CHECK_EQ(
        std::memcmp(&st.amRoute.vactrol, &st.tmRoute.vactrol, sizeof(aalto2mod::Vactrol)), 0
    );
    // The rest of the entry is not the tuning's to touch.
    CHECK_EQ(st.osc, osc);
    CHECK_EQ(st.fm, 0.f);
    CHECK(!st.tmMeterValid);

    // The same rate again: nothing is computed.
    st.amRoute.vactrol.y = 0.75f;
    aalto2mod::tuneVactrols(st, 1.f / kHostRate, counting);
    CHECK_EQ(g_calcCoeffsCalls, 2);
    CHECK_EQ(st.amRoute.vactrol.y, 0.75f);

    // Another rate: tuned anew, both, and what each vactrol stands at is kept, so that a
    // fade in the course of a rate change goes on from where it is.
    st.tmRoute.vactrol.y = 0.25f;
    g_calcCoeffsCalls = 0;
    aalto2mod::tuneVactrols(st, 1.f / 96000.f, counting);
    CHECK_EQ(g_calcCoeffsCalls, 2);
    CHECK_EQ(st.vactrolOneOverRate, 1.f / 96000.f);
    CHECK_EQ(st.amRoute.vactrol.oneOverRate, 1.f / 96000.f);
    CHECK_EQ(st.tmRoute.vactrol.oneOverRate, 1.f / 96000.f);
    CHECK_NEAR(st.amRoute.vactrol.coefUp, 0.0523359589f, 1e-9f);
    CHECK_NEAR(st.tmRoute.vactrol.coefUp, 0.0523359589f, 1e-9f);
    CHECK_EQ(st.amRoute.vactrol.y, 0.75f);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.25f);

    // A rate that is none, with the entry tuned: the tuning stays, and nothing is computed.
    g_calcCoeffsCalls = 0;
    aalto2mod::tuneVactrols(st, 0.f, counting);
    CHECK_EQ(g_calcCoeffsCalls, 0);
    CHECK_EQ(st.vactrolOneOverRate, 1.f / 96000.f);
}

// An entry that was never tuned moves its crossfades by nothing: every rate of its
// vactrols is zero, so their step is zero. Its routes are switched on and run, and
// write nothing: dry, and never a sample the least bit different.
TEST(the_routes_of_an_untuned_entry_stay_dry)
{
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = aalto2mod::stateFor(osc);
    CHECK(isReset(st));
    st.am = 1.f;
    st.timbreMod = 1.f;
    st.index = kFull;
    setIndexRow(st, kFull);

    alignas(16) float block[kFloatsPerRow];
    alignas(16) float before[kFloatsPerRow];
    alignas(16) float mod[kFloatsPerRow];
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        block[i] = patternAt(i) / 64.f; // the pattern, within the range of a timbre
        mod[i] = static_cast<float>(i) / 32.f - 1.f;
    }
    std::memcpy(before, block, sizeof before);

    for (int invocation = 0; invocation < 2; ++invocation) {
        startInvocation(st);
        for (int call = 0; call < 2; ++call) {
            aalto2mod::afterCore(block, nullptr, mod, nullptr, osc, api());
            aalto2mod::timbreMod(block, mod, osc, api());
        }
    }
    CHECK_EQ(firstDifference(block, before, kFloatsPerRow), kFloatsPerRow);
    CHECK_EQ(st.amRoute.vactrol.y, 0.f);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.f);
    CHECK_EQ(st.amRoute.block.samples[kFloatsPerRow - 1], 0.f);
    CHECK_EQ(st.tmRoute.block.samples[kFloatsPerRow - 1], 0.f);
    // The routes ran all the same: the meter is folded, of the block the core is about
    // to read: the knob's own value, untouched. The pattern rises, so its first sample
    // is the least and its last the greatest.
    CHECK(st.tmMeterValid);
    CHECK_EQ(st.tmMeterMin, before[0]);
    CHECK_EQ(st.tmMeterMax, before[kFloatsPerRow - 1]);
}

// ---- The after-core hook ---------------------------------------------------------------------

namespace {

// The modulator of the after-core tests, and the carrier the core wrote: -0.125 … -8,
// and the pattern, 0.25 … 16.
void fillAmBuffers(float (&mod)[kFloatsPerRow])
{
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        mod[i] = -static_cast<float>(i + 1) * 0.125f;
    }
}

} // namespace

// The hook finds its oscillator's entry by pointer and never claims one. So the entry
// is claimed here first, with stateFor as the voice hook claims it and tuned as the
// voice hook tunes it, and the hook is called for the same oscillator.
TEST(afterCore_runs_the_am_route_while_it_is_on_and_from_its_first_step_on)
{
    // The buffers of one core call: the carrier the core wrote, and the modulator it
    // kept. The modulated carrier is the carrier times the modulator.
    alignas(16) float carrier[kFloatsPerRow];
    alignas(16) float mod[kFloatsPerRow];
    fillAmBuffers(mod);

    // The oscillator, and the entry claimed for it: a new one, so everything in it is
    // zero but the vactrols, tuned as above. in7 and the frame are null: the probe is
    // off, and nothing else in the hook reads them.
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = claimedAndTuned(osc);
    CHECK_EQ(st.osc, osc);
    CHECK_EQ(st.amRoute.vactrol.y, 0.f);

    // One oscillator invocation for the owner, as the voice hook leaves it and the two
    // core calls follow: the entry's AM toggle at `am` and its index row at `index`,
    // real units from sample to sample (what the voice hook keeps when nothing is
    // patched into the knob), over a fresh copy of the carrier each. What the two calls
    // wrote is kept in `written`.
    alignas(16) float written[2][kFloatsPerRow];
    const auto invoke = [&](float am, float index) {
        st.am = am;
        st.index = index;
        setIndexRow(st, index);
        startInvocation(st);
        for (size_t half = 0; half < 2; ++half) {
            for (size_t i = 0; i < kFloatsPerRow; ++i) {
                carrier[i] = patternAt(i);
            }
            aalto2mod::afterCore(carrier, nullptr, mod, nullptr, osc, api());
            std::memcpy(written[half], carrier, sizeof carrier);
        }
    };
    // Both calls left the carrier as the core wrote it.
    const auto untouched = [&] {
        for (size_t half = 0; half < 2; ++half) {
            for (size_t i = 0; i < kFloatsPerRow; ++i) {
                CHECK_EQ(written[half][i], patternAt(i));
            }
        }
    };
    // The crossfade factor of every core sample of an invocation that found the vactrol
    // at `start`, with the route `on`: the vactrol stepped over the depth of the entry's
    // row as the hook steps it, one step a host sample, each value held for the two core
    // samples after its host sample. Both calls are held to it:
    // carrier * ((1 - r) + r * mod).
    const auto crossfadedFrom = [&](double start, bool on) {
        double factors[kFloatsPerRow];
        double y = start;
        for (size_t h = 0; h < kFloatsPerRow; ++h) {
            const float reading = st.indexRow[h];
            y = steppedOnce(
                y, on ? aalto2mod::depthFromIndex(reading) : 0.0, st.amRoute.vactrol
            );
            factors[h] = y;
        }
        for (size_t half = 0; half < 2; ++half) {
            for (size_t i = 0; i < kFloatsPerRow; ++i) {
                const double r = factors[half * kHalfRow + i / 2];
                const double expected = patternAt(i) * ((1.0 - r) + r * mod[i]);
                // The float factor drifts from the double one by the rounding of a few
                // steps' worth, and a sample feels that in proportion to how far the
                // crossfade can move it.
                const double swing = std::fabs(patternAt(i) * (static_cast<double>(mod[i]) - 1.0));
                CHECK_NEAR(written[half][i], expected, 1e-5 * (1.0 + swing));
            }
        }
    };
    const auto y = [&] { return static_cast<double>(st.amRoute.vactrol.y); };

    // ---- Off, with the whole index knob behind it, and nothing to fade out: untouched ---
    invoke(0.f, kFull);
    untouched();
    CHECK_EQ(y(), 0.0);

    // ---- On, with the knob at zero: nothing to modulate, nothing touched ---------------
    invoke(1.f, 0.f);
    untouched();
    CHECK_EQ(y(), 0.0);

    // ---- On, the knob full: the crossfade starts from zero and rises toward the full
    // depth. One invocation in, the vactrol is where the plugin's own was after its first
    // block on a depth of 1 (dsp_tests.cpp): 0.999146283. ---------------------------------
    invoke(1.f, kFull);
    crossfadedFrom(0.0, true);
    CHECK_EQ(st.amRoute.vactrol.y, 0.999146283f);
    // Five more, and it is at rest, a hair short of the full depth.
    for (size_t i = 0; i < 5; ++i) {
        invoke(1.f, kFull);
    }
    CHECK_EQ(st.amRoute.vactrol.y, 0.999999762f);

    // ---- On, the knob at half: the crossfade now falls toward half the depth, at the
    // release's rate, a fiftieth of the rise's: 7 ms to half of the way, and 81
    // invocations to be settled. The rise before it took three.
    // --------------------------------------------------------------------------------------
    invoke(1.f, kFull / 2);
    crossfadedFrom(0.999999762, true);
    for (size_t i = 0; i < 127; ++i) {
        invoke(1.f, kFull / 2);
    }
    // It rests a float's step short of the half: 1.49e-5 above it, from where a release
    // step of 0.002 no longer reaches the value. (The rise had stopped 2.4e-7 short.)
    CHECK_EQ(st.amRoute.vactrol.y, 0.500014901f);

    // ---- Switched off with the crossfade up: the route keeps running, back to dry. Not
    // cut off, which would leave the crossfade standing, and not left standing either. --
    const double yHalf = y();
    invoke(0.f, kFull);
    crossfadedFrom(yHalf, false);
    CHECK(y() < yHalf);
    CHECK(y() > 0.0);

    // ---- Still on, the knob down to zero: the same fade --------------------------------
    const double yFading = y();
    invoke(1.f, 0.f);
    crossfadedFrom(yFading, false);
    CHECK(y() < yFading);
    CHECK(y() > 0.0);

    // ---- The toggle's threshold: from half on the route is on, below half it is off ----
    const double yLower = y();
    invoke(0.5f, kFull);
    crossfadedFrom(yLower, true);
    CHECK(y() > yLower);
    const double yRising = y();
    invoke(0.49f, kFull);
    crossfadedFrom(yRising, false);
    CHECK(y() < yRising);

    // ---- The end of the fade with the toggle off: there is none. The plugin's vactrol
    // has no cut-off, and the route's is the plugin's. From the rest, zeros fed, it
    // stands after each invocation where the plugin's own stood after as many blocks of
    // a release, and so on down the plugin's curve: 18 per cent of the ring modulation
    // is left 25 ms after the switch-off, 8.8 per cent after 55 ms, 3.6 after 135 ms and
    // 0.9 after 449 ms (dsp_tests.cpp has the table).
    // --------------------------------------------------------------------------
    for (size_t i = 0; i < 8; ++i) {
        invoke(1.f, kFull);
    }
    CHECK_EQ(st.amRoute.vactrol.y, 0.999999762f);
    size_t invocations = 0;
    const auto releaseFor = [&](size_t count) {
        while (invocations < count) {
            invoke(0.f, kFull);
            ++invocations;
        }
    };
    releaseFor(6);
    CHECK_EQ(st.amRoute.vactrol.y, 0.465695918f);
    releaseFor(19);
    CHECK_EQ(st.amRoute.vactrol.y, 0.181805432f);
    releaseFor(41);
    CHECK_EQ(st.amRoute.vactrol.y, 0.0884985626f);
    releaseFor(101);
    CHECK_EQ(st.amRoute.vactrol.y, 0.0357593447f);
    releaseFor(337);
    CHECK_EQ(st.amRoute.vactrol.y, 0.00930956285f);
    // Eleven thousand two hundred invocations on, 14.9 s, the vactrol is still above
    // zero and the route still runs, stepping it and writing ...
    releaseFor(11'200);
    CHECK(y() > 0.0);
    CHECK(y() < 1e-8);
    CHECK(st.amRoute.stepped);
    // ... but what it writes no longer reaches the carrier: bit for bit what the core
    // wrote, this modulator being as large as 8. (The plugin's own, on the same
    // release: exactly dry for such a modulator from its 707,715th sample, 14.74 s.)
    untouched();

    // ---- The same with the toggle on and the knob at zero -------------------------------
    for (size_t i = 0; i < 8; ++i) {
        invoke(1.f, kFull);
    }
    CHECK_EQ(st.amRoute.vactrol.y, 0.999999762f);
    invocations = 0;
    const auto fadeFor = [&](size_t count) {
        while (invocations < count) {
            invoke(1.f, 0.f);
            ++invocations;
        }
    };
    fadeFor(19);
    CHECK_EQ(st.amRoute.vactrol.y, 0.181805432f);
    fadeFor(11'200);
    CHECK(y() > 0.0);
    CHECK(y() < 1e-8);
    untouched();
}

TEST(afterCore_leaves_the_carrier_alone_while_the_oscillator_has_no_entry)
{
    // The hook goes to its oscillator's entry by pointer. An oscillator without one —
    // the one way is the all-fresh overflow — must find its carrier as the core wrote
    // it, whatever its toggles are.
    static unsigned char noEntry[16] = {}; // an address no test before claimed
    const void* const osc = noEntry;
    CHECK_EQ(aalto2mod::lookupState(osc), nullptr);

    alignas(16) float carrier[kFloatsPerRow];
    alignas(16) float before[kFloatsPerRow];
    alignas(16) float mod[kFloatsPerRow];
    fillAmBuffers(mod);
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        carrier[i] = patternAt(i);
    }
    std::memcpy(before, carrier, sizeof before);

    aalto2mod::afterCore(carrier, nullptr, mod, nullptr, osc, api());
    CHECK_EQ(firstDifference(carrier, before, kFloatsPerRow), kFloatsPerRow);
    // The hook claimed nothing for it either.
    CHECK_EQ(aalto2mod::lookupState(osc), nullptr);

    // The same call does write the carrier of an oscillator whose entry says the route
    // is on: these are buffers the route acts on.
    static unsigned char routed[16] = {};
    aalto2mod::OscState& st = claimedAndTuned(routed);
    st.am = 1.f;
    st.index = kFull;
    setIndexRow(st, kFull);
    aalto2mod::afterCore(carrier, nullptr, mod, nullptr, routed, api());
    CHECK(firstDifference(carrier, before, kFloatsPerRow) < kFloatsPerRow);
}

TEST(afterCore_takes_its_depth_from_the_index_row_and_not_from_the_knob)
{
    // The depth is the index row, the mod index as the patch leaves it. The knob's own
    // value in the entry has no say: with the knob full and the row empty there is
    // nothing to modulate, and with the knob at zero and the row full the crossfade is
    // the full one.
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = claimedAndTuned(osc);
    st.am = 1.f;

    alignas(16) float carrier[kFloatsPerRow];
    alignas(16) float before[kFloatsPerRow];
    alignas(16) float mod[kFloatsPerRow];
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        mod[i] = static_cast<float>(i) / 32.f - 1.f;
    }
    const auto call = [&](float knob, float row) {
        st.index = knob;
        setIndexRow(st, row);
        startInvocation(st);
        for (size_t i = 0; i < kFloatsPerRow; ++i) {
            carrier[i] = patternAt(i);
        }
        std::memcpy(before, carrier, sizeof before);
        aalto2mod::afterCore(carrier, nullptr, mod, nullptr, osc, api());
    };

    // The knob full, the row at zero: the carrier as the core wrote it.
    call(kFull, 0.f);
    CHECK_EQ(firstDifference(carrier, before, kFloatsPerRow), kFloatsPerRow);
    CHECK_EQ(st.amRoute.vactrol.y, 0.f);
    // The knob at zero, the row full: the crossfade rises from zero toward the full depth.
    call(0.f, kFull);
    CHECK(firstDifference(carrier, before, kFloatsPerRow) < kFloatsPerRow);
    CHECK(st.amRoute.vactrol.y > 0.f);
    CHECK_EQ(st.amRoute.vactrol.y, 0.999146283f);
}

TEST(afterCore_takes_its_depth_from_the_index_row_half_by_half)
{
    // An invocation is two core calls, the first over the first half of the entry's
    // index row and the second over the second. FM is off and the knob at zero: the
    // row is an envelope that has only reached the second half.
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = claimedAndTuned(osc);
    st.fm = 0.f;
    st.index = 0.f;
    st.am = 1.f;
    setIndexRow(st, 0.f);
    for (size_t i = kHalfRow; i < kFloatsPerRow; ++i) {
        st.indexRow[i] = kFull;
    }

    alignas(16) float carrier[kFloatsPerRow];
    alignas(16) float before[kFloatsPerRow];
    alignas(16) float mod[kFloatsPerRow];
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        mod[i] = static_cast<float>(i) / 32.f - 1.f;
    }
    const auto call = [&] {
        for (size_t i = 0; i < kFloatsPerRow; ++i) {
            carrier[i] = patternAt(i);
        }
        std::memcpy(before, carrier, sizeof before);
        aalto2mod::afterCore(carrier, nullptr, mod, nullptr, osc, api());
    };

    // The first core call: its half of the row is at zero, and the carrier is untouched.
    // The vactrol has not been stepped: the route has nothing to do yet.
    CHECK_EQ(st.amRoute.call, 0);
    call();
    CHECK_EQ(firstDifference(carrier, before, kFloatsPerRow), kFloatsPerRow);
    CHECK_EQ(st.amRoute.vactrol.y, 0.f);
    CHECK(!st.amRoute.stepped);
    // The second: its half is at the full knob. The vactrol is stepped now, once, over
    // the whole row, and the crossfade rises in this half from zero.
    call();
    CHECK(firstDifference(carrier, before, kFloatsPerRow) < kFloatsPerRow);
    const float y = st.amRoute.vactrol.y;
    CHECK(y > 0.f);
    CHECK(st.amRoute.stepped);
    // The invocation is over, and the voice hook starts the count over. In the next one
    // the row is at zero: the first core call fades what is left of the crossfade, and
    // goes on stepping the vactrol.
    CHECK_EQ(st.amRoute.call, 0);
    aalto2mod::keepIndexRow(st, nullptr); // the next invocation's block, its row at zero
    call();
    CHECK(st.amRoute.vactrol.y < y);
    CHECK(st.amRoute.stepped);
}

// ---- The core-timbre hook --------------------------------------------------------

namespace {

// Every other sample a negative zero and the rest 0.25 … 16: a timbre buffer that
// the route's clamp rewrites at every sample, even where the route would add nothing.
float clampedAt(size_t i)
{
    return (i % 2 == 0) ? -0.0f : static_cast<float>(i + 1) * 0.25f;
}

} // namespace

// The hook finds its oscillator's entry by pointer and never claims one. So the entry
// is claimed here first, with stateFor as the voice hook claims it, tuned as the
// voice hook tunes it, and the hook is called for the same oscillator. The test gives
// the entry its own toggle and index values and checks that the sweep starts at zero.
TEST(timbreMod_runs_the_route_while_it_is_on_and_from_its_first_step_on)
{
    // The buffers of one core call at the site: the timbre the core is about to consume,
    // and the modulator its first loop has just written, here between -1 and 1.
    alignas(16) float timbre[kFloatsPerRow];
    alignas(16) float mod[kFloatsPerRow];
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        mod[i] = static_cast<float>(i) / 32.f - 1.f; // -1 … 0.96875
    }

    // The oscillator, and the entry claimed for it: a new one, so everything in it is
    // zero but the vactrols, tuned for a 48 kHz host.
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = claimedAndTuned(osc);
    CHECK_EQ(st.osc, osc);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.f);
    // Neither the FM nor the AM toggle has a say in the timbre route ...
    st.fm = 1.f;
    st.am = 1.f;
    // ... and the AM route's crossfade is not the timbre route's to move.
    st.amRoute.vactrol.y = 0.5f;

    // One oscillator invocation for the owner, as the voice hook leaves it and the two
    // core calls follow: the entry's timbre toggle at `toggle` and its index row at
    // `index`, real units from sample to sample, over a fresh copy of the timbre buffer
    // each: clampedAt's, where every write shows, or the knob at 0.5, where the swing
    // never reaches the clamp. What the two calls wrote is kept in `written`.
    alignas(16) float written[2][kFloatsPerRow];
    const auto invoke = [&](float toggle, float index, bool clampable) {
        st.timbreMod = toggle;
        st.index = index;
        setIndexRow(st, index);
        startInvocation(st);
        for (size_t half = 0; half < 2; ++half) {
            for (size_t i = 0; i < kFloatsPerRow; ++i) {
                timbre[i] = clampable ? clampedAt(i) : 0.5f;
            }
            aalto2mod::timbreMod(timbre, mod, osc, api());
            std::memcpy(written[half], timbre, sizeof timbre);
        }
    };
    // The hook left the timbre as the resampler drew it, and has nothing to fade.
    const auto idle = [&](float toggle, float index) {
        invoke(toggle, index, true);
        for (size_t half = 0; half < 2; ++half) {
            for (size_t i = 0; i < kFloatsPerRow; ++i) {
                CHECK_EQ(bitsOf(written[half][i]), bitsOf(clampedAt(i)));
            }
        }
        CHECK_EQ(st.tmRoute.vactrol.y, 0.f);
    };
    // The hook wrote both blocks by the sweep, clamp(0.5 + r * mod), with r the
    // crossfade factor of the invocation that found the vactrol at `start`, as the
    // after-core test has it. The reference clamps like the route: within one call the
    // factor passes the ends of the knob's range.
    const auto sweptFrom = [&](double start, bool on) {
        double factors[kFloatsPerRow];
        double y = start;
        for (size_t h = 0; h < kFloatsPerRow; ++h) {
            const float reading = st.indexRow[h];
            y = steppedOnce(
                y, on ? aalto2mod::depthFromIndex(reading) : 0.0, st.tmRoute.vactrol
            );
            factors[h] = y;
        }
        for (size_t half = 0; half < 2; ++half) {
            for (size_t i = 0; i < kFloatsPerRow; ++i) {
                const double r = factors[half * kHalfRow + i / 2];
                const double v = 0.5 + r * static_cast<double>(mod[i]);
                const double expected = !(v > 0.0) ? 0.0 : (v > 1.0 ? 1.0 : v);
                CHECK_NEAR(written[half][i], expected, 1e-5);
            }
        }
    };
    const auto y = [&] { return static_cast<double>(st.tmRoute.vactrol.y); };

    // ---- Off, with the whole index knob behind it, and nothing to fade out --------------
    idle(0.f, kFull);

    // ---- On, the knob at zero: nothing to modulate, nothing touched ---------------------
    idle(1.f, 0.f);

    // ---- On, with a reading that is not a number: the same. It must not latch the route -
    idle(1.f, std::numeric_limits<float>::quiet_NaN());

    // ---- On, the knob full: the sweep starts from zero and ramps toward its full size ---
    invoke(1.f, kFull, false);
    sweptFrom(0.0, true);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.999146283f);
    for (size_t i = 0; i < 5; ++i) {
        invoke(1.f, kFull, false);
    }
    CHECK_EQ(st.tmRoute.vactrol.y, 0.999999762f);

    // ---- On, the knob at half: the sweep now aims at half the depth, at the release's
    // rate: 81 invocations to be settled
    // --------------------------------------------------------------------------------------
    invoke(1.f, kFull / 2, false);
    sweptFrom(0.999999762, true);
    for (size_t i = 0; i < 127; ++i) {
        invoke(1.f, kFull / 2, false);
    }
    // As above, it rests 1.49e-5 above the half.
    CHECK_EQ(st.tmRoute.vactrol.y, 0.500014901f);

    // ---- Switched off with the sweep up: the route keeps running, back to the knob. Not
    // cut off, which would leave the sweep standing, and not left standing either. --------
    const double yHalf = y();
    invoke(0.f, kFull, false);
    sweptFrom(yHalf, false);
    CHECK(y() < yHalf);
    CHECK(y() > 0.0);

    // ---- Still on, the knob down to zero: the same fade ---------------------------------
    const double yFading = y();
    invoke(1.f, 0.f, false);
    sweptFrom(yFading, false);
    CHECK(y() < yFading);
    CHECK(y() > 0.0);

    // ---- The toggle's threshold: from half on the route is on, below half it is off -----
    const double yLower = y();
    invoke(0.5f, kFull, false);
    sweptFrom(yLower, true);
    CHECK(y() > yLower);
    const double yRising = y();
    invoke(0.49f, kFull, false);
    sweptFrom(yRising, false);
    CHECK(y() < yRising);

    // ---- The end of the fade with the toggle off: there is none. From the rest, zeros
    // fed, the vactrol stands after each invocation where the plugin's own stood after
    // as many blocks of a release, and so on down the plugin's curve.
    // --------------------------------------------------------------------------
    for (size_t i = 0; i < 8; ++i) {
        invoke(1.f, kFull, false);
    }
    CHECK_EQ(st.tmRoute.vactrol.y, 0.999999762f);
    size_t invocations = 0;
    const auto releaseFor = [&](size_t count) {
        while (invocations < count) {
            invoke(0.f, kFull, false);
            ++invocations;
        }
    };
    releaseFor(6);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.465695918f);
    releaseFor(19);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.181805432f);
    releaseFor(41);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.0884985626f);
    releaseFor(101);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.0357593447f);
    releaseFor(337);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.00930956285f);
    // Ten thousand invocations on the sweep is too small to move the knob's 0.5 by a
    // bit: the buffer is as the resampler drew it, bit for bit ...
    releaseFor(10'000);
    CHECK(y() > 0.0);
    CHECK(y() < 1e-7);
    for (size_t half = 0; half < 2; ++half) {
        for (size_t i = 0; i < kFloatsPerRow; ++i) {
            CHECK_EQ(written[half][i], 0.5f);
        }
    }
    // ... and the route runs all the same. Over a buffer that shows a write — negative
    // zeros the clamp turns, values past the top of the range — it writes still: the
    // sweep is not over, only too small to be heard.
    invoke(0.f, kFull, true);
    CHECK_EQ(bitsOf(written[1][0]), 0u);            // -0.0, as the clamp writes it
    CHECK_EQ(written[1][kFloatsPerRow - 1], 1.f);   // 16, clamped at the top of the range

    // ---- The same end with the toggle on and the knob at zero ---------------------------
    for (size_t i = 0; i < 8; ++i) {
        invoke(1.f, kFull, false);
    }
    CHECK_EQ(st.tmRoute.vactrol.y, 0.999999762f);
    invocations = 0;
    const auto fadeFor = [&](size_t count) {
        while (invocations < count) {
            invoke(1.f, 0.f, false);
            ++invocations;
        }
    };
    fadeFor(19);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.181805432f);
    fadeFor(10'000);
    CHECK(y() > 0.0);
    CHECK(y() < 1e-7);
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        CHECK_EQ(written[1][i], 0.5f);
    }

    // Through all of it, the AM route's crossfade is as it was left, and the entry is
    // still its oscillator's.
    CHECK_EQ(st.amRoute.vactrol.y, 0.5f);
    CHECK_EQ(st.osc, osc);
}

TEST(timbreMod_leaves_the_timbre_alone_while_the_oscillator_has_no_entry)
{
    // As for the after-core hook: an oscillator without an entry must find its timbre
    // buffer as the resampler drew it, whatever its toggles are.
    static unsigned char noEntry[16] = {}; // an address no test before claimed
    const void* const osc = noEntry;
    CHECK_EQ(aalto2mod::lookupState(osc), nullptr);

    alignas(16) float timbre[kFloatsPerRow];
    alignas(16) float before[kFloatsPerRow];
    alignas(16) float mod[kFloatsPerRow];
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        timbre[i] = clampedAt(i);
        mod[i] = static_cast<float>(i) / 32.f - 1.f;
    }
    std::memcpy(before, timbre, sizeof before);

    aalto2mod::timbreMod(timbre, mod, osc, api());
    CHECK_EQ(firstDifference(timbre, before, kFloatsPerRow), kFloatsPerRow);
    // The hook claimed nothing for it either.
    CHECK_EQ(aalto2mod::lookupState(osc), nullptr);

    // The same call does write the buffer of an oscillator whose entry says the route
    // is on: these are buffers the route acts on.
    static unsigned char routed[16] = {};
    aalto2mod::OscState& st = claimedAndTuned(routed);
    st.timbreMod = 1.f;
    st.index = kFull;
    setIndexRow(st, kFull);
    aalto2mod::timbreMod(timbre, mod, routed, api());
    CHECK(firstDifference(timbre, before, kFloatsPerRow) < kFloatsPerRow);
}

TEST(timbreMod_takes_its_depth_from_the_index_row_and_not_from_the_knob)
{
    // As for the after-core hook: the depth is the index row, the mod index as the
    // patch leaves it, and the knob's own value in the entry has no say.
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = claimedAndTuned(osc);
    st.timbreMod = 1.f;

    alignas(16) float timbre[kFloatsPerRow];
    alignas(16) float before[kFloatsPerRow];
    alignas(16) float mod[kFloatsPerRow];
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        mod[i] = static_cast<float>(i) / 32.f - 1.f;
    }
    const auto call = [&](float knob, float row) {
        st.index = knob;
        setIndexRow(st, row);
        startInvocation(st);
        for (size_t i = 0; i < kFloatsPerRow; ++i) {
            timbre[i] = 0.5f;
        }
        std::memcpy(before, timbre, sizeof before);
        aalto2mod::timbreMod(timbre, mod, osc, api());
    };

    // The knob full, the row at zero: the timbre as the resampler drew it, and nothing
    // measured.
    call(kFull, 0.f);
    CHECK_EQ(firstDifference(timbre, before, kFloatsPerRow), kFloatsPerRow);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.f);
    CHECK(!st.tmMeterValid);
    // The knob at zero, the row full: the sweep rises from zero toward the full depth,
    // and the meter takes its block.
    call(0.f, kFull);
    CHECK(firstDifference(timbre, before, kFloatsPerRow) < kFloatsPerRow);
    CHECK(st.tmRoute.vactrol.y > 0.f);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.999146283f);
    CHECK(st.tmMeterValid);
    float least;
    float greatest;
    extremesOf(timbre, least, greatest);
    CHECK_EQ(st.tmMeterMin, least);
    CHECK_EQ(st.tmMeterMax, greatest);
    // Below and above the knob, as the modulator is.
    CHECK(least < 0.5f);
    CHECK(greatest > 0.5f);
}

TEST(timbreMod_takes_its_depth_from_the_index_row_half_by_half)
{
    // An invocation is two core calls, the first over the first half of the entry's
    // index row and the second over the second. FM is off and the knob at zero: the
    // row is an envelope that has only reached the second half, and the timbre knob is
    // at zero, where a sweep can only go up.
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = claimedAndTuned(osc);
    st.fm = 0.f;
    st.index = 0.f;
    st.timbreMod = 1.f;
    setIndexRow(st, 0.f);
    for (size_t i = kHalfRow; i < kFloatsPerRow; ++i) {
        st.indexRow[i] = kFull;
    }

    alignas(16) float timbre[kFloatsPerRow];
    alignas(16) float before[kFloatsPerRow];
    alignas(16) float mod[kFloatsPerRow];
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        mod[i] = static_cast<float>(i) / 32.f - 1.f;
    }
    const auto call = [&] {
        for (size_t i = 0; i < kFloatsPerRow; ++i) {
            timbre[i] = 0.f;
        }
        std::memcpy(before, timbre, sizeof before);
        aalto2mod::timbreMod(timbre, mod, osc, api());
    };

    // The first core call: its half of the row is at zero. The timbre is untouched, not
    // a sample of it written, the vactrol not stepped, and nothing is measured.
    CHECK_EQ(st.tmRoute.call, 0);
    call();
    CHECK_EQ(firstDifference(timbre, before, kFloatsPerRow), kFloatsPerRow);
    CHECK_EQ(st.tmRoute.vactrol.y, 0.f);
    CHECK(!st.tmRoute.stepped);
    CHECK(!st.tmMeterValid);
    // The second: its half is at the full knob. The vactrol is stepped now, once, over
    // the whole row, the sweep starts rising, and the block it wrote is the meter:
    // nothing below the knob, where the clamp holds it.
    call();
    CHECK(firstDifference(timbre, before, kFloatsPerRow) < kFloatsPerRow);
    CHECK(st.tmRoute.vactrol.y > 0.f);
    CHECK(st.tmRoute.stepped);
    CHECK(st.tmMeterValid);
    float least;
    float greatest;
    extremesOf(timbre, least, greatest);
    CHECK_EQ(least, 0.f);
    CHECK_EQ(st.tmMeterMin, least);
    CHECK_EQ(st.tmMeterMax, greatest);
    CHECK(greatest > 0.f);
    const float y = st.tmRoute.vactrol.y;
    // The invocation is over, and the voice hook starts the count over. In the next one
    // the row is at zero: the first core call fades what is left of the sweep, and
    // measures that all the same. (The pair of the invocation before is the meter
    // hook's to take; here it is marked taken.)
    CHECK_EQ(st.tmRoute.call, 0);
    st.tmMeterValid = false;
    aalto2mod::keepIndexRow(st, nullptr);
    call();
    CHECK(st.tmRoute.vactrol.y < y);
    CHECK(st.tmRoute.stepped);
    CHECK(st.tmMeterValid);
}

// ---- The timbre-meter hook -------------------------------------------------------------------

namespace {

// Where the plugin keeps the timbre meter, from its own instructions and not from the
// mod's constants, so that a wrong constant shows here:
// - processVoice's x19 is the voice at + 0x350 (`add x19, x20, #0x350` at 0x2227c, x20
//   being the voice's start);
// - its pass stores the timbre pair from x19: 0x4498 in `str d26, [x19, #0x4498]` at
//   0x28174 is the index row's least and the timbre row's follows, and 0x45c0 is the
//   `x9` of `str s27, [x19, x9]` at 0x2817c;
// - the byte that guards the pass is at the voice's start + 0x499c: the prologue
//   stores it there (`strb w8, [x20, x9]` at 0x22258, x9 = 0x499c) and the pass reads
//   it there (`ldrb w8, [x20, x28]` at 0x27d14, x28 = 0x499c).
constexpr size_t kStockX19 = 0x350;             // into the voice
constexpr size_t kStockTimbreLeast = 0x449c;    // from x19
constexpr size_t kStockTimbreGreatest = 0x45c0; // from x19
constexpr size_t kStockEditorByte = 0x499c;     // from the voice's start

// A voice as the timbre-meter hook is given it: its kStockX19 bytes, then the place x19
// points at, and after it the meter rows and the editor byte.
constexpr size_t kVoiceBytes = kStockEditorByte + 16;

// Every byte its own, so that a write anywhere in the voice shows. On top of that the
// timbre pair as the plugin's own pass leaves it, the knob's `position` twice, and the
// editor byte: whether that pass ran in this call.
void fillVoice(unsigned char* voice, float position, bool editorVisible)
{
    for (size_t i = 0; i < kVoiceBytes; ++i) {
        voice[i] = static_cast<unsigned char>(i * 5 + 1);
    }
    std::memcpy(voice + kStockX19 + kStockTimbreLeast, &position, sizeof position);
    std::memcpy(voice + kStockX19 + kStockTimbreGreatest, &position, sizeof position);
    voice[kStockEditorByte] = editorVisible ? 1 : 0;
}

// The voice's x19.
unsigned char* x19Of(unsigned char* voice)
{
    return voice + kStockX19;
}

float floatIn(const unsigned char* voice, size_t offset)
{
    float value;
    std::memcpy(&value, voice + offset, sizeof value);
    return value;
}

// Two modulators, one on each side of zero, both shallower than the knob's distance to
// the ends of the range: with the timbre knob at 0.5 and the index knob full, the low
// one takes the route's output below the knob and the high one above it, and at the
// full depth neither block runs into the clamp. One that does is made further down,
// with the knob at 0.75.
float modLow(size_t i)
{
    return -0.4f + static_cast<float>(i) / 640.f;
}

float modHigh(size_t i)
{
    return 0.3f + static_cast<float>(i) / 640.f;
}

// One core call of the timbre route for `osc`, as its hook sees it: the entry's toggle
// at `toggle` and its index row at `index`, real units from sample to sample, the timbre
// buffer filled with the knob's `knob`, and one of the two modulators. `first` says the
// call is the first core call of its oscillator invocation, which the voice hook has
// just prepared; a call that is not first is the second, and follows a first one.
void coreCall(
    const void* osc, aalto2mod::OscState& st, bool first, float toggle, float index, float knob,
    bool high, float* timbre
)
{
    if (first) {
        startInvocation(st);
    }
    st.timbreMod = toggle;
    st.index = index;
    setIndexRow(st, index);
    float mod[kFloatsPerRow];
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        timbre[i] = knob;
        mod[i] = high ? modHigh(i) : modLow(i);
    }
    aalto2mod::timbreMod(timbre, mod, osc, api());
}

} // namespace

TEST(the_timbre_meter_lies_where_the_plugin_stores_it)
{
    // Aalto 2 build 2.0.3, arm64 slice. The constants the mod stores the pair with are
    // the places its own instructions name (the literals above), each from the base that
    // instruction uses.
    namespace b = aalto2mod::b203;
    CHECK_EQ(b::kVoiceX19Offset, kStockX19);
    // Both meter rows are from x19, as `str d26, [x19, #0x4498]` is.
    CHECK_EQ(b::kVoiceMeterTimbreLeastFromX19, kStockTimbreLeast);
    CHECK_EQ(b::kVoiceMeterTimbreGreatestFromX19, kStockTimbreGreatest);
    // The editor byte is from the voice's start, as `strb` and `ldrb` are.
    CHECK_EQ(b::kVoiceEditorVisible, kStockEditorByte);
    // Two rows as long as the plugin's table of modulatable parameters, 73 entries of
    // four bytes, timbre the 39th of them.
    CHECK_EQ(b::kVoiceMeterCount, 73u);
    CHECK_EQ(b::kVoiceMeterGreatestFromX19 - b::kVoiceMeterLeastFromX19, 73u * 4u);
    CHECK_EQ(b::kVoiceMeterTimbreLeastFromX19 - b::kVoiceMeterLeastFromX19, 38u * 4u);
    CHECK_EQ(b::kVoiceMeterTimbreGreatestFromX19 - b::kVoiceMeterGreatestFromX19, 38u * 4u);
}

// The timbre route measures itself as it runs: each core call folds its block, as the
// core is about to read it, into the entry's timbre meter. The entry is claimed here
// first, as the voice hook claims it, and the route runs for the same oscillator.
TEST(timbreMod_measures_the_route_over_the_whole_invocation)
{
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = claimedAndTuned(osc);
    CHECK_EQ(st.osc, osc);
    CHECK(!st.tmMeterValid);

    alignas(16) float timbre[kFloatsPerRow];

    // ---- The route off, and nothing to fade out: no block is measured --------------------
    coreCall(osc, st, true, 0.f, kFull, 0.5f, false, timbre);
    CHECK(!st.tmMeterValid);
    // ---- On, the knob at zero: the same, bit for bit as far as the route goes ------------
    coreCall(osc, st, true, 1.f, 0.f, 0.5f, false, timbre);
    CHECK(!st.tmMeterValid);

    // ---- On, the knob full, the sweep rising from zero: the first block the route wrote is
    // the meter, as the core reads it ---------------------------------------------------------
    coreCall(osc, st, true, 1.f, kFull, 0.5f, false, timbre);
    float least;
    float greatest;
    extremesOf(timbre, least, greatest);
    CHECK(st.tmMeterValid);
    CHECK_EQ(st.tmMeterMin, least);
    CHECK_EQ(st.tmMeterMax, greatest);
    // Below the knob, as the modulator is.
    CHECK(greatest < 0.5f);

    // The hook with the route's pair is the one to take it. A voice with the editor closed
    // is enough here: the pair is taken and stored nowhere.
    alignas(16) unsigned char closed[kVoiceBytes];
    fillVoice(closed, 0.5f, false);
    void* const closedX19 = x19Of(closed);
    const auto takePair = [&] {
        aalto2mod::timbreMeter(osc, closedX19);
        CHECK(!st.tmMeterValid);
    };
    takePair();

    // ---- The sweep at its full size: whole invocations, two core calls each. Then one
    // invocation, the modulator below zero in its first call and above in its second. The
    // second block widens the meter on its own side and leaves the other side to the first
    // --------------------------------------------------------------------------------------
    for (int i = 0; i < 256; ++i) {
        coreCall(osc, st, i % 2 == 0, 1.f, kFull, 0.5f, false, timbre);
    }
    takePair();

    coreCall(osc, st, true, 1.f, kFull, 0.5f, false, timbre);
    float lowLeast;
    float lowGreatest;
    extremesOf(timbre, lowLeast, lowGreatest);
    CHECK(lowGreatest < 0.5f);
    CHECK_EQ(st.tmMeterMin, lowLeast);
    CHECK_EQ(st.tmMeterMax, lowGreatest);

    coreCall(osc, st, false, 1.f, kFull, 0.5f, true, timbre);
    float highLeast;
    float highGreatest;
    extremesOf(timbre, highLeast, highGreatest);
    CHECK(highLeast > 0.5f);
    CHECK_EQ(st.tmMeterMin, lowLeast);
    CHECK_EQ(st.tmMeterMax, highGreatest);

    // ---- A later invocation inside the meter's range, the knob at half depth: nothing shrinks
    coreCall(osc, st, true, 1.f, kFull / 2, 0.5f, false, timbre);
    extremesOf(timbre, least, greatest);
    CHECK(least > lowLeast);
    CHECK(greatest < highGreatest);
    CHECK_EQ(st.tmMeterMin, lowLeast);
    CHECK_EQ(st.tmMeterMax, highGreatest);

    // ---- One that runs into the clamp, the timbre knob at 0.75: the meter gives at that side
    coreCall(osc, st, true, 1.f, kFull, 0.75f, true, timbre);
    extremesOf(timbre, least, greatest);
    CHECK_EQ(greatest, 1.f);
    CHECK_EQ(st.tmMeterMin, lowLeast);
    CHECK_EQ(st.tmMeterMax, 1.f);

    // ---- The hook takes the pair, and with it the invocation is over: the next one measures
    // afresh, and a call in which the route does not run measures nothing ----------------------
    takePair();
    st.tmRoute.vactrol.y = 0.f;
    coreCall(osc, st, true, 0.f, kFull, 0.5f, false, timbre);
    CHECK(!st.tmMeterValid);
    coreCall(osc, st, true, 1.f, kFull, 0.5f, false, timbre);
    extremesOf(timbre, least, greatest);
    CHECK_EQ(st.tmMeterMin, least);
    CHECK_EQ(st.tmMeterMax, greatest);
    // The clamp of the invocation before is left behind with its pair.
    CHECK(greatest < 1.f);
}

// The timbre-meter hook stores what the route measured over the pair the plugin's own
// pass stored, and touches nothing else in the voice.
TEST(timbreMeter_stores_the_routes_pair_over_the_plugins)
{
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = claimedAndTuned(osc);

    // The voice as the meter pass leaves it in this call: the knob at 0.5, and the editor
    // byte set as the prologue copies it while the editor is open.
    alignas(16) unsigned char voice[kVoiceBytes];
    fillVoice(voice, 0.5f, true);
    void* const x19 = x19Of(voice);

    alignas(16) float timbre[kFloatsPerRow];
    // The sweep settled: whole invocations, and the one that settled it over.
    for (int i = 0; i < 256; ++i) {
        coreCall(osc, st, i % 2 == 0, 1.f, kFull, 0.5f, false, timbre);
    }
    aalto2mod::timbreMeter(osc, x19); // that invocation is over
    fillVoice(voice, 0.5f, true);     // the pass of the call that follows
    CHECK(!st.tmMeterValid);

    // An invocation's two core calls, below the knob, then above.
    coreCall(osc, st, true, 1.f, kFull, 0.5f, false, timbre);
    float lowLeast;
    float lowGreatest;
    extremesOf(timbre, lowLeast, lowGreatest);
    coreCall(osc, st, false, 1.f, kFull, 0.5f, true, timbre);
    float highLeast;
    float highGreatest;
    extremesOf(timbre, highLeast, highGreatest);

    aalto2mod::timbreMeter(osc, x19);

    // The meter is the route's swing over the invocation, each side of where the knob
    // stands, in place of the knob's position.
    CHECK(lowLeast < 0.5f);
    CHECK(highGreatest > 0.5f);
    CHECK_EQ(floatIn(voice, kStockX19 + kStockTimbreLeast), lowLeast);
    CHECK_EQ(floatIn(voice, kStockX19 + kStockTimbreGreatest), highGreatest);
    // The pair is taken, and nothing else in the voice was touched.
    CHECK(!st.tmMeterValid);
    alignas(16) unsigned char expected[kVoiceBytes];
    fillVoice(expected, 0.5f, true);
    std::memcpy(expected + kStockX19 + kStockTimbreLeast, &lowLeast, sizeof lowLeast);
    std::memcpy(expected + kStockX19 + kStockTimbreGreatest, &highGreatest, sizeof highGreatest);
    CHECK_EQ(std::memcmp(voice, expected, kVoiceBytes), 0);
}

TEST(timbreMeter_stores_an_invocations_pair_once)
{
    // The pass of the next call stores the knob's pair again. With the route idle in that
    // call, nothing is to replace it: the pair of the invocation before is spent.
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = claimedAndTuned(osc);

    alignas(16) unsigned char voice[kVoiceBytes];
    alignas(16) unsigned char expected[kVoiceBytes];
    void* const x19 = x19Of(voice);
    alignas(16) unsigned char closed[kVoiceBytes];
    fillVoice(closed, 0.5f, false); // takes a pair and stores it nowhere
    void* const closedX19 = x19Of(closed);
    alignas(16) float timbre[kFloatsPerRow];

    // The sweep settled, and the invocation that settled it over.
    for (int i = 0; i < 256; ++i) {
        coreCall(osc, st, i % 2 == 0, 1.f, kFull, 0.5f, false, timbre);
    }
    aalto2mod::timbreMeter(osc, closedX19);
    CHECK(!st.tmMeterValid);

    // An invocation with the route on, and its pair stored.
    coreCall(osc, st, true, 1.f, kFull, 0.5f, false, timbre);
    float least;
    float greatest;
    extremesOf(timbre, least, greatest);
    fillVoice(voice, 0.5f, true);
    aalto2mod::timbreMeter(osc, x19);
    CHECK_EQ(floatIn(voice, kStockX19 + kStockTimbreLeast), least);
    CHECK_EQ(floatIn(voice, kStockX19 + kStockTimbreGreatest), greatest);

    // The next call: the same buffers, the route switched off in it and its vactrol at
    // zero, the editor still open.
    st.tmRoute.vactrol.y = 0.f;
    coreCall(osc, st, true, 0.f, kFull, 0.5f, true, timbre);
    CHECK(!st.tmMeterValid);
    fillVoice(voice, 0.5f, true);
    fillVoice(expected, 0.5f, true);
    aalto2mod::timbreMeter(osc, x19);
    CHECK_EQ(std::memcmp(voice, expected, kVoiceBytes), 0);
}

TEST(timbreMeter_leaves_the_meters_as_the_plugin_left_them_while_the_editor_is_closed)
{
    // The plugin's pass does not run with the editor closed, and this hook's store does not
    // either: the route may run in that call, the voice stays as it is.
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = claimedAndTuned(osc);

    alignas(16) unsigned char voice[kVoiceBytes];
    alignas(16) unsigned char expected[kVoiceBytes];
    void* const x19 = x19Of(voice);
    alignas(16) float timbre[kFloatsPerRow];

    fillVoice(voice, 0.5f, false);
    fillVoice(expected, 0.5f, false);
    coreCall(osc, st, true, 1.f, kFull, 0.5f, false, timbre);
    CHECK(st.tmMeterValid);
    aalto2mod::timbreMeter(osc, x19);
    CHECK_EQ(std::memcmp(voice, expected, kVoiceBytes), 0);
    // The pair is taken all the same: it belongs to that invocation, and is not to show in
    // a later one.
    CHECK(!st.tmMeterValid);

    // The editor opens. A call in which the route is idle has nothing to store ...
    voice[kStockEditorByte] = 1;
    expected[kStockEditorByte] = 1;
    st.tmRoute.vactrol.y = 0.f; // the sweep of the call before starts over here
    coreCall(osc, st, true, 1.f, 0.f, 0.5f, false, timbre);
    CHECK(!st.tmMeterValid);
    aalto2mod::timbreMeter(osc, x19);
    CHECK_EQ(std::memcmp(voice, expected, kVoiceBytes), 0);

    // ... and one in which it runs stores: the closed editor above was refused for its
    // byte, and for nothing else.
    coreCall(osc, st, true, 1.f, kFull, 0.5f, false, timbre);
    aalto2mod::timbreMeter(osc, x19);
    CHECK(std::memcmp(voice, expected, kVoiceBytes) != 0);
    float least;
    float greatest;
    extremesOf(timbre, least, greatest);
    CHECK_EQ(floatIn(voice, kStockX19 + kStockTimbreLeast), least);
    CHECK_EQ(floatIn(voice, kStockX19 + kStockTimbreGreatest), greatest);
}

TEST(timbreMeter_leaves_the_voice_alone_while_no_pair_is_waiting)
{
    // No entry, the all-fresh overflow: nothing is claimed, nothing is written.
    static unsigned char noEntry[16] = {}; // an address no test before claimed
    const void* const osc = noEntry;
    CHECK_EQ(aalto2mod::lookupState(osc), nullptr);

    alignas(16) unsigned char voice[kVoiceBytes];
    alignas(16) unsigned char expected[kVoiceBytes];
    void* const x19 = x19Of(voice);
    alignas(16) float timbre[kFloatsPerRow];
    fillVoice(voice, 0.5f, true);
    fillVoice(expected, 0.5f, true);

    aalto2mod::timbreMeter(osc, x19);
    CHECK_EQ(std::memcmp(voice, expected, kVoiceBytes), 0);
    CHECK_EQ(aalto2mod::lookupState(osc), nullptr);

    // An entry whose route did not run in the invocation: switched off, or on with the
    // knob at zero. The voice stays as it is.
    static unsigned char idle[16] = {};
    aalto2mod::OscState& st = claimedAndTuned(idle);
    coreCall(idle, st, true, 0.f, kFull, 0.5f, false, timbre);
    CHECK(!st.tmMeterValid);
    aalto2mod::timbreMeter(idle, x19);
    CHECK_EQ(std::memcmp(voice, expected, kVoiceBytes), 0);
    coreCall(idle, st, true, 1.f, 0.f, 0.5f, true, timbre);
    CHECK(!st.tmMeterValid);
    aalto2mod::timbreMeter(idle, x19);
    CHECK_EQ(std::memcmp(voice, expected, kVoiceBytes), 0);

    // The same call does store for it once its route has run: these are the buffers.
    coreCall(idle, st, true, 1.f, kFull, 0.5f, false, timbre);
    aalto2mod::timbreMeter(idle, x19);
    CHECK(std::memcmp(voice, expected, kVoiceBytes) != 0);
}

TEST(timbreMeter_releases_the_voice_hooks_invocation_lease)
{
    // The voice hook pins its oscillator's entry for the invocation and leaves the pin
    // held; the timbre-meter hook is the terminal hook and releases it, whether or not
    // it stores a meter pair.
    g_readings = Readings{1.f, 0.f, 0.f, 0.f}; // FM on, so the gate hands the block on
    aalto2mod::ml::Api fake = api();
    fake.realFloatValueAtPath = &readStore;
    alignas(16) unsigned char synthBytes[aalto2mod::b203::kSynthParamStore + 16] = {};
    alignas(
        16
    ) static unsigned char oscStorage[aalto2mod::b203::kOscVactrolOneOverRate + sizeof(float)] = {};
    const void* const osc = oscStorage;
    alignas(16) float rows[kBlockFloats] = {};

    const float* const block = aalto2mod::onVoiceOscillator(osc, synthBytes, rows, fake);
    CHECK_EQ(block, static_cast<const float*>(rows));
    aalto2mod::OscState* const st = aalto2mod::lookupState(osc);
    CHECK(st != nullptr);
    CHECK(st->voiceLease);

    alignas(16) unsigned char voice[kVoiceBytes];
    fillVoice(voice, 0.5f, true);
    aalto2mod::timbreMeter(osc, x19Of(voice));
    CHECK(!st->voiceLease);

    // A second terminal-hook call, and one for an oscillator without an entry, are
    // harmless.
    aalto2mod::timbreMeter(osc, x19Of(voice));
    CHECK(!st->voiceLease);
    static unsigned char noEntry[16] = {};
    aalto2mod::timbreMeter(noEntry, x19Of(voice));
}

// ---- The AM meter ----------------------------------------------------------------------------

namespace {

// The magnitude of the carrier amplitude factor the AM route leaves at one core sample:
// a sample the route leaves dry counts as 1, a negative factor at its magnitude, and the
// result is held to the dial's 0…1 range as afterCore's fold holds it.
float amMagnitude(float r, float mod)
{
    if (!(r > 0.f)) {
        return 1.f;
    }
    const float gain = std::fabs((1.f - r) + r * mod);
    if (!(gain > 0.f)) {
        return 0.f;
    }
    return gain > 1.f ? 1.f : gain;
}

// Where the AM-meter hook reads and writes in AaltoSynth::processBlock, from the
// plugin's own instructions and not from the mod's constants:
// - the carrier-out entry is 68 of the table at 0x458650;
// - the pair of a one-voice entry is taken from the first and last sample of its
//   64-float signal block at synth + 0x49e40 + 0x100 * index, and stored at sp + 0x5c0
//   (`str s2, [sp, #0x5c0]` at 0x20174) before the editor check at 0x2017c;
// - the hook's site word is `ldrb w8, [x19, #0x1fc]` and the cmp that follows is at
//   0x20180;
// - every synth has eight voice slots, kVoiceStride apart, each oscillator at +0x4b0.
constexpr uint32_t kStockAmMeterSite = 0x2017c;
constexpr uint32_t kStockAmMeterWord = 0x3947f268u;
constexpr uint32_t kStockAmMeterReturn = 0x20180;
constexpr uint32_t kStockCarrierOutIndex = 68;
constexpr uint32_t kStockParamSignalBase = 0x49e40;
constexpr uint32_t kStockPublisherPairOffset = 0x5c0;
constexpr uint32_t kStockVoiceCount = 8;

// A synthesizer's worth of bytes for the AM-meter test: from its start to the end of the
// last voice's oscillator slot. AaltoSynth is only an address here; nothing in amMeter
// reads the bytes as fields. The eight oscillator addresses are the ones amMeter computes
// from the synth pointer.
constexpr size_t kSynthBytes = (kStockVoiceCount - 1) * aalto2mod::b203::kVoiceStride +
                               aalto2mod::b203::kVoiceOscillatorOffset + 16;

unsigned char* voiceOsc(unsigned char* synth, uint32_t v)
{
    return synth + static_cast<size_t>(v) * aalto2mod::b203::kVoiceStride +
           aalto2mod::b203::kVoiceOscillatorOffset;
}

} // namespace

TEST(the_am_meter_lies_where_the_plugin_publishes_the_carrier_out_pair)
{
    namespace b = aalto2mod::b203;
    CHECK_EQ(b::kSiteAmMeter, kStockAmMeterSite);
    CHECK_EQ(b::kWordAmMeter, kStockAmMeterWord);
    CHECK_EQ(b::kReturnAmMeter, kStockAmMeterReturn);
    CHECK_EQ(b::kReturnAmMeter, b::kSiteAmMeter + 4);
    CHECK_EQ(b::kMeterIndexCarrierOut, kStockCarrierOutIndex);
    CHECK_EQ(b::kSynthParamSignalBase, kStockParamSignalBase);
    CHECK_EQ(b::kPublisherPairStackOffset, kStockPublisherPairOffset);
    CHECK_EQ(b::kVoiceCount, kStockVoiceCount);
}

// The AM route measures itself as it runs: each core call folds the magnitude of its
// amplitude factor over the block into the entry's AM meter, and the pair covers the
// whole invocation. The entry is claimed here first, as the voice hook claims it.
TEST(afterCore_measures_the_AM_routes_amplitude_range)
{
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = claimedAndTuned(osc);
    CHECK(!st.amMeterValid);

    alignas(16) float carrier[kFloatsPerRow];
    alignas(16) float mod[kFloatsPerRow];
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        mod[i] = -0.9f + 1.8f * static_cast<float>(i) / 63.f;
    }
    const auto call = [&](bool first, float toggle, float index) {
        if (first) {
            startInvocation(st);
        }
        st.am = toggle;
        st.index = index;
        setIndexRow(st, index);
        for (size_t i = 0; i < kFloatsPerRow; ++i) {
            carrier[i] = 1.f;
        }
        aalto2mod::afterCore(carrier, nullptr, mod, nullptr, osc, api());
    };

    // ---- The route off, and on with the knob at zero: nothing to measure -------------------
    call(true, 0.f, kFull);
    CHECK(!st.amMeterValid);
    call(true, 1.f, 0.f);
    CHECK(!st.amMeterValid);

    // ---- On at full depth: both core calls of one invocation are folded --------------------
    call(true, 1.f, kFull);
    call(false, 1.f, kFull);
    CHECK(st.amRoute.stepped);
    CHECK(st.amRoute.vactrol.y > 0.99f && st.amRoute.vactrol.y <= 1.f);
    float least = 1.f;
    float greatest = 0.f;
    for (int coreCall = 0; coreCall < 2; ++coreCall) {
        for (size_t i = 0; i < kFloatsPerRow; ++i) {
            const float r = st.amRoute.block.samples[
                coreCall * kHalfRow + i / aalto2mod::kCoreCallsPerVoiceBlock];
            const float magnitude = amMagnitude(r, mod[i]);
            if (magnitude < least) {
                least = magnitude;
            }
            if (magnitude > greatest) {
                greatest = magnitude;
            }
        }
    }
    CHECK(st.amMeterValid);
    CHECK_EQ(st.amMeterMin, least);
    CHECK_EQ(st.amMeterMax, greatest);
    // The modulator runs from -0.9 to +0.9: at full depth the factor is the modulator,
    // so the amplitude range spans most of 0 to 0.9, its negative side counted by magnitude.
    CHECK(least >= 0.f && least < 0.2f);
    CHECK(greatest > 0.5f && greatest <= 1.f);

    // ---- A later invocation measures afresh once the publisher has spent the pair -------
    st.amMeterValid = false; // what amMeter does with a pair in the next test
    call(true, 1.f, kFull / 2.f);
    call(false, 1.f, kFull / 2.f);
    CHECK(st.amMeterValid);
    float halfLeast = 1.f;
    float halfGreatest = 0.f;
    for (int coreCall = 0; coreCall < 2; ++coreCall) {
        for (size_t i = 0; i < kFloatsPerRow; ++i) {
            const float r = st.amRoute.block.samples[
                coreCall * kHalfRow + i / aalto2mod::kCoreCallsPerVoiceBlock];
            const float magnitude = amMagnitude(r, mod[i]);
            if (magnitude < halfLeast) {
                halfLeast = magnitude;
            }
            if (magnitude > halfGreatest) {
                halfGreatest = magnitude;
            }
        }
    }
    CHECK_EQ(st.amMeterMin, halfLeast);
    CHECK_EQ(st.amMeterMax, halfGreatest);
}

TEST(afterCore_measures_the_AM_route_on_while_it_releases)
{
    static unsigned char oscStorage[16] = {}; // an address no test before used
    const void* const osc = oscStorage;
    aalto2mod::OscState& st = claimedAndTuned(osc);
    alignas(16) float carrier[kFloatsPerRow];
    alignas(16) float mod[kFloatsPerRow];
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
        mod[i] = -0.5f + static_cast<float>(i) / 63.f;
    }
    const auto call = [&](bool first, float toggle, float index) {
        if (first) {
            startInvocation(st);
        }
        st.am = toggle;
        st.index = index;
        setIndexRow(st, index);
        for (size_t i = 0; i < kFloatsPerRow; ++i) {
            carrier[i] = 1.f;
        }
        aalto2mod::afterCore(carrier, nullptr, mod, nullptr, osc, api());
    };
    const auto expectedRange = [&](float& lo, float& hi) {
        lo = 1.f;
        hi = 0.f;
        for (int coreCall = 0; coreCall < 2; ++coreCall) {
            for (size_t i = 0; i < kFloatsPerRow; ++i) {
                const float r = st.amRoute.block.samples[
                    coreCall * kHalfRow + i / aalto2mod::kCoreCallsPerVoiceBlock];
                const float magnitude = amMagnitude(r, mod[i]);
                if (magnitude < lo) {
                    lo = magnitude;
                }
                if (magnitude > hi) {
                    hi = magnitude;
                }
            }
        }
    };

    // Settled at full depth: the factor is the modulator, whose magnitude spans 0 to 0.5.
    for (int n = 0; n < 32; ++n) {
        call(true, 1.f, kFull);
        call(false, 1.f, kFull);
    }
    st.amMeterValid = false;
    call(true, 1.f, kFull);
    call(false, 1.f, kFull);
    float settledLeast;
    float settledGreatest;
    expectedRange(settledLeast, settledGreatest);
    CHECK(st.amMeterValid);
    CHECK_EQ(st.amMeterMin, settledLeast);
    CHECK_EQ(st.amMeterMax, settledGreatest);
    CHECK(settledLeast < 0.01f);
    CHECK(settledGreatest > 0.49f);

    // Switched off: the vactrol releases, the route keeps running, and its amplitude
    // factor moves back toward the dry 1. The meter follows the release; it keeps no
    // stale extreme from the settled full-depth pair.
    st.amMeterValid = false;
    call(true, 0.f, kFull);
    call(false, 0.f, kFull);
    float releaseLeast;
    float releaseGreatest;
    expectedRange(releaseLeast, releaseGreatest);
    CHECK(st.amMeterValid);
    CHECK_EQ(st.amMeterMin, releaseLeast);
    CHECK_EQ(st.amMeterMax, releaseGreatest);
    CHECK(releaseLeast > settledLeast);
    CHECK(releaseGreatest <= 1.f);
    CHECK(releaseGreatest >= releaseLeast);
}

TEST(amMeter_replaces_the_carrier_out_pair_with_the_level_times_the_AM_range)
{
    alignas(16) static unsigned char synthBytes[kSynthBytes] = {};
    unsigned char* const synth = synthBytes;

    // Two voices measured AM in this block: voice 0 and voice 7, the last slot. The pair
    // is the union of their ranges, least with least and greatest with greatest.
    aalto2mod::OscState& v0 = aalto2mod::stateFor(voiceOsc(synth, 0));
    aalto2mod::OscState& v7 = aalto2mod::stateFor(voiceOsc(synth, 7));
    v0.amMeterMin = 0.2f;
    v0.amMeterMax = 0.8f;
    v0.amMeterValid = true;
    v7.amMeterMin = 0.05f;
    v7.amMeterMax = 0.6f;
    v7.amMeterValid = true;
    // Voice 3 has an entry but no AM pair waiting: it changes nothing.
    aalto2mod::OscState& v3 = aalto2mod::stateFor(voiceOsc(synth, 3));
    v3.amMeterValid = false;

    // The publisher's stock pair for the carrier-out level over the block, and the pair
    // of an oscillator of another synth that must not be touched.
    float pair[2] = {0.25f, 0.75f};
    alignas(16) static unsigned char otherStorage[16] = {};
    aalto2mod::OscState& other = aalto2mod::stateFor(otherStorage);
    other.amMeterMin = 0.9f;
    other.amMeterMax = 0.95f;
    other.amMeterValid = true;

    // Every other table entry's pair is the publisher's own and is left alone, consuming
    // nothing; only entry 68, the carrier's output level, is the AM route's.
    float otherPair[2] = {0.4f, 0.6f};
    aalto2mod::amMeter(synth, 38, otherPair);
    CHECK_EQ(otherPair[0], 0.4f);
    CHECK_EQ(otherPair[1], 0.6f);
    CHECK(v0.amMeterValid);
    CHECK(v7.amMeterValid);
    CHECK(other.amMeterValid);

    aalto2mod::amMeter(synth, 68, pair);
    CHECK_EQ(pair[0], 0.25f * 0.05f);
    CHECK_EQ(pair[1], 0.75f * 0.8f);
    // The pair of each voice that measured one is spent; nothing lingers into the next
    // block. Another synth's entry, and this synth's voice with no pair, are untouched.
    CHECK(!v0.amMeterValid);
    CHECK(!v7.amMeterValid);
    CHECK(!v3.amMeterValid);
    CHECK(other.amMeterValid);
    CHECK_EQ(other.amMeterMin, 0.9f);
    CHECK_EQ(other.amMeterMax, 0.95f);

    // With no pair waiting the stock pair stands as the publisher left it.
    const float stock[2] = {0.3f, 0.7f};
    pair[0] = stock[0];
    pair[1] = stock[1];
    aalto2mod::amMeter(synth, 68, pair);
    CHECK_EQ(pair[0], stock[0]);
    CHECK_EQ(pair[1], stock[1]);

    // A single voice, and the level pair the publisher found beyond the dial's range:
    // the dial's pair is clamped to 0…1, and its ends stay in order.
    v3.amMeterMin = 0.5f;
    v3.amMeterMax = 1.f;
    v3.amMeterValid = true;
    pair[0] = -0.5f;
    pair[1] = 2.f;
    aalto2mod::amMeter(synth, 68, pair);
    CHECK_EQ(pair[0], 0.f);
    CHECK_EQ(pair[1], 1.f);
    CHECK(!v3.amMeterValid);
    CHECK(other.amMeterValid);
}

TEST(amMeter_leaves_the_pair_alone_while_the_oscillator_has_no_entry)
{
    alignas(16) static unsigned char synthBytes[kSynthBytes] = {};
    float pair[2] = {0.4f, 0.6f};
    aalto2mod::amMeter(synthBytes, 68, pair);
    CHECK_EQ(pair[0], 0.4f);
    CHECK_EQ(pair[1], 0.6f);
    CHECK_EQ(aalto2mod::lookupState(voiceOsc(synthBytes, 0)), nullptr);
    CHECK_EQ(aalto2mod::lookupState(voiceOsc(synthBytes, 7)), nullptr);
}
