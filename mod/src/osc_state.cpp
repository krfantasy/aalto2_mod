#include "osc_state.hpp"

#include "aalto_build.hpp"
#include "dsp_facts.hpp"

#include <atomic>
#include <cstddef>

namespace aalto2mod {

namespace {

// The state table. Static storage, zero-initialised: every slot starts free
// (osc == nullptr), and nothing here is constructed or initialised at run time.
OscState g_table[kOscTableSize];

// Where the next victim of a full table comes from. It starts at 0 and advances by
// one per attempt on a full table, which for a single thread — the only case the
// unit test pins — is one per replacement. An atomic, so that parallel threads
// never race on it; constant-initialized, so its first use initialises nothing.
std::atomic<size_t> g_cursor{0};

// The pointer is the only field of a slot that more than one thread touches, and
// only through this reference: every claim is one compare-exchange on it. The
// values of a slot are its owner's alone, so nothing else needs to be atomic.
using SlotPointer = std::atomic_ref<const void*>;
static_assert(SlotPointer::is_always_lock_free);

const void* ownerOf(OscState& slot) {
  return SlotPointer(slot.osc).load(std::memory_order_acquire);
}

// One claim: the slot becomes `osc`'s only if its pointer still equals `expected`,
// the value that was seen. Otherwise `expected` receives what it holds now.
bool claim(OscState& slot, const void*& expected, const void* osc) {
  return SlotPointer(slot.osc).compare_exchange_strong(
      expected, osc, std::memory_order_acq_rel, std::memory_order_acquire);
}

// A new owner starts from zero: no depth behind it, and its routes faded out.
void resetValues(OscState& slot) {
  slot.fm = 0.f;
  slot.am = 0.f;
  slot.timbreMod = 0.f;
  slot.index = 0.f;
  slot.amSmoother.y = 0.f;
  slot.tmSmoother.y = 0.f;
}

}  // namespace

OscState& stateFor(const void* osc) {
  // 1. The oscillator may already own a slot.
  for (OscState& slot : g_table) {
    if (ownerOf(slot) == osc) {
      return slot;
    }
  }

  // 2. Claim one. Every attempt is a compare-exchange from the pointer that was
  //    seen to the new one, so a slot that changed under us is never taken.
  for (;;) {
    // 2a. The first free slot in index order.
    for (OscState& slot : g_table) {
      if (ownerOf(slot) != nullptr) {
        continue;
      }
      const void* expected = nullptr;
      if (claim(slot, expected, osc)) {
        resetValues(slot);
        return slot;
      }
      // Lost the exchange: another oscillator took the slot meanwhile, unless it
      // was claimed for this very oscillator, in which case it is ours already.
      if (expected == osc) {
        return slot;
      }
    }

    // 2b. The table is full: replace the slot at the cursor.
    const size_t victim =
        g_cursor.fetch_add(1, std::memory_order_relaxed) % kOscTableSize;
    OscState& slot = g_table[victim];
    const void* expected = ownerOf(slot);
    if (expected == osc) {
      return slot;
    }
    if (claim(slot, expected, osc)) {
      resetValues(slot);
      return slot;
    }
    // Lost the exchange: the victim changed under us. Start over; the cursor has
    // moved on, so the next candidate is the next slot.
  }
}

// The four paths, built at compile time: nothing is initialised on the audio thread.
constexpr ml::Path kPathOscFm = ml::makePath("osc/fm");
constexpr ml::Path kPathOscAm = ml::makePath("osc/am");
constexpr ml::Path kPathOscTimbreMod = ml::makePath("osc/timbre_mod");
constexpr ml::Path kPathOscIndex = ml::makePath("osc/index");

void refreshOscState(const ml::Api& api, OscState& st, const void* synth) {
  const void* store =
      static_cast<const unsigned char*>(synth) + b203::kSynthParamStore;
  st.fm = api.realFloatValueAtPath(store, kPathOscFm);
  st.am = api.realFloatValueAtPath(store, kPathOscAm);
  st.timbreMod = api.realFloatValueAtPath(store, kPathOscTimbreMod);
  st.index = api.realFloatValueAtPath(store, kPathOscIndex);
}

bool fmGateCloses(const OscState& st) {
  return st.fm < 0.5f;
}

void applyFmGate(const OscState& st, float* rows) {
  if (rows == nullptr || !fmGateCloses(st)) {
    return;
  }
  constexpr size_t kRowFloats = b203::kVoiceRowStride / sizeof(float);
  float* row = rows + static_cast<size_t>(kRowIndex) * kRowFloats;
  for (size_t i = 0; i < kRowFloats; ++i) {
    row[i] = 0.f;
  }
}

}  // namespace aalto2mod
