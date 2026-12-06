#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "osc_state.hpp"

// The state table test uses its own synthetic pointers, so it does not depend on any
// other test having touched stateFor: the table starts empty and this is the only
// test that fills it.

TEST(stateFor_keeps_64_distinct_oscillators) {
  // 65 distinct addresses: 64 to fill the table, one more to evict.
  unsigned char storage[65 * 16];
  const void* p[65];
  for (size_t i = 0; i < 65; ++i) {
    p[i] = storage + i * 16;
  }

  // 64 distinct pointers: 64 distinct entries, each remembering its pointer.
  aalto2mod::OscState* entry[64];
  for (size_t i = 0; i < 64; ++i) {
    entry[i] = &aalto2mod::stateFor(p[i]);
    CHECK_EQ(entry[i]->osc, p[i]);
  }
  for (size_t i = 0; i < 64; ++i) {
    for (size_t j = i + 1; j < 64; ++j) {
      CHECK(entry[i] != entry[j]);
    }
  }

  // Asking again for an existing pointer returns the same entry.
  for (size_t i = 0; i < 64; ++i) {
    CHECK_EQ(&aalto2mod::stateFor(p[i]), entry[i]);
  }

  // The 65th pointer reuses one slot (the table still has 64 entries) and that entry
  // now holds the new pointer. The round-robin cursor starts at slot 0.
  aalto2mod::OscState& evicted = aalto2mod::stateFor(p[64]);
  CHECK_EQ(&evicted, entry[0]);
  CHECK_EQ(evicted.osc, p[64]);
  CHECK_EQ(&aalto2mod::stateFor(p[64]), entry[0]);

  // Every pointer that is in the table keeps its own entry from then on: slot 1 is
  // untouched, and the evicted pointer, asked again, comes back at the next cursor
  // slot and stays there.
  CHECK_EQ(&aalto2mod::stateFor(p[1]), entry[1]);
  aalto2mod::OscState& back = aalto2mod::stateFor(p[0]);
  CHECK(back.osc == p[0]);
  CHECK(&back != entry[0]);
  CHECK_EQ(&aalto2mod::stateFor(p[0]), &back);
}
