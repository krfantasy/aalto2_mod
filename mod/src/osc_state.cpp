#include "osc_state.hpp"

#include "aalto_build.hpp"

#include <cstdint>

namespace aalto2mod {

// The state table: zero-initialised static storage, filled in on the audio thread
// and never re-initialised there. The cursor is the round-robin replacement slot
// once the table is full.
namespace {
OscState g_table[kOscTableSize];
size_t g_cursor = 0;
size_t g_count = 0;
}  // namespace

OscState& stateFor(const void* osc) {
  for (size_t i = 0; i < g_count; ++i) {
    if (g_table[i].osc == osc) {
      return g_table[i];
    }
  }
  if (g_count < kOscTableSize) {
    g_table[g_count].osc = osc;
    return g_table[g_count++];
  }
  OscState& slot = g_table[g_cursor];
  slot.osc = osc;
  g_cursor = g_cursor + 1 == kOscTableSize ? 0 : g_cursor + 1;
  return slot;
}

// The four paths, built at compile time: nothing is initialised on the audio thread.
constexpr ml::Path kPathOscFm = ml::makePath("osc/fm");
constexpr ml::Path kPathOscAm = ml::makePath("osc/am");
constexpr ml::Path kPathOscTimbreMod = ml::makePath("osc/timbre_mod");
constexpr ml::Path kPathOscIndex = ml::makePath("osc/index");

void refreshOscState(CurrentOsc& c, const void* synth) {
  const void* store =
      static_cast<const unsigned char*>(synth) + b203::kSynthParamStore;
  const ml::Api& api = ml::pluginApi();
  c.fm = api.realFloatValueAtPath(store, kPathOscFm);
  c.am = api.realFloatValueAtPath(store, kPathOscAm);
  c.timbreMod = api.realFloatValueAtPath(store, kPathOscTimbreMod);
  c.index = api.realFloatValueAtPath(store, kPathOscIndex);
}

// Zero-initialised at load, before any audio runs.
CurrentOsc g_aalto2mod_current{};

}  // namespace aalto2mod
