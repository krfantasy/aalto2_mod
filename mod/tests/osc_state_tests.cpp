#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "fake_api.hpp"
#include "osc_state.hpp"

#include "aalto_build.hpp"
#include "dsp_facts.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

// stateFor's table is process-wide static storage. The stateFor test is the first to
// touch it, so for it the table starts empty, with every slot free: the reads test
// before it works on an entry of its own. The after-core test at the end of the file
// comes after the stateFor test on purpose: it is the only other one that reaches the
// table.

namespace {

// What the fake store was asked, and through which pointer. File-scope, because the
// fake has to be a plain function to fit ml::Api's function-pointer entry.
const void* g_seenStore = nullptr;
int g_reads = 0;

// A distinct value per path, keyed on the Path elements: a hash over the segment
// hashes and nothing else, so that no two paths read alike and the value does not
// depend on which path is asked first. 23 bits, so every value is exact in a float.
float valueForPath(const aalto2mod::ml::Path& path) {
  uint64_t hash = 1469598103934665603ull;
  for (size_t i = 0; i < path.size; ++i) {
    hash = (hash ^ path.elements[i]) * 1099511628211ull;
  }
  return static_cast<float>(hash & 0x7fffffull);
}

float fakeRealFloatValueAtPath(const void* store, aalto2mod::ml::Path path) {
  g_seenStore = store;
  ++g_reads;
  return valueForPath(path);
}

}  // namespace

TEST(refreshOscState_reads_the_four_paths_from_the_store) {
  aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
  api.realFloatValueAtPath = &fakeRealFloatValueAtPath;
  g_seenStore = nullptr;
  g_reads = 0;

  // The four readings must be four different numbers for the checks below to mean
  // anything: a path asked for the wrong toggle would then read as another value.
  using aalto2mod::ml::makePath;
  const float values[4] = {valueForPath(makePath("osc/fm")), valueForPath(makePath("osc/am")),
                           valueForPath(makePath("osc/timbre_mod")), valueForPath(makePath("osc/index"))};
  for (size_t i = 0; i < 4; ++i) {
    for (size_t j = i + 1; j < 4; ++j) {
      CHECK(values[i] != values[j]);
    }
  }

  // AaltoSynth is only an address here. Its ParameterStore sits at kSynthParamStore.
  alignas(16) unsigned char synthBytes[aalto2mod::b203::kSynthParamStore + 16] = {};
  const void* const synth = synthBytes;
  const void* const osc = synthBytes + aalto2mod::b203::kSynthParamStore + 8;
  aalto2mod::OscState st{osc, -1.f, -1.f, -1.f, -1.f, {0.f}};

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

TEST(stateFor_keeps_64_distinct_oscillators) {
  // 65 distinct addresses: 64 to fill the table, one more to evict.
  unsigned char storage[65 * 16];
  const void* p[65];
  for (size_t i = 0; i < 65; ++i) {
    p[i] = storage + i * 16;
  }

  // 64 distinct pointers: 64 distinct entries, the first free slot in index order,
  // each remembering its pointer and starting from zeroed values.
  aalto2mod::OscState* entry[64];
  for (size_t i = 0; i < 64; ++i) {
    entry[i] = &aalto2mod::stateFor(p[i]);
    CHECK_EQ(entry[i]->osc, p[i]);
    CHECK_EQ(entry[i]->fm, 0.f);
    CHECK_EQ(entry[i]->am, 0.f);
    CHECK_EQ(entry[i]->timbreMod, 0.f);
    CHECK_EQ(entry[i]->index, 0.f);
    CHECK_EQ(entry[i]->amSmoother.y, 0.f);
  }
  for (size_t i = 0; i < 64; ++i) {
    for (size_t j = i + 1; j < 64; ++j) {
      CHECK(entry[i] != entry[j]);
    }
  }

  // Asking again for an existing pointer returns the same entry, with whatever the
  // owner last wrote into it.
  entry[7]->fm = 3.f;
  entry[7]->index = 11.f;
  CHECK_EQ(&aalto2mod::stateFor(p[7]), entry[7]);
  CHECK_EQ(entry[7]->fm, 3.f);
  CHECK_EQ(entry[7]->index, 11.f);

  // The table is full. The 65th pointer reuses slot 0, the first slot of the
  // replacement cursor, and that entry is reset for its new owner: its values, and
  // the crossfade its AM route was in the middle of.
  entry[0]->fm = 5.f;
  entry[0]->am = 6.f;
  entry[0]->timbreMod = 7.f;
  entry[0]->index = 8.f;
  entry[0]->amSmoother.y = 0.25f;
  aalto2mod::OscState& fifth = aalto2mod::stateFor(p[64]);
  CHECK_EQ(&fifth, entry[0]);
  CHECK_EQ(fifth.osc, p[64]);
  CHECK_EQ(fifth.fm, 0.f);
  CHECK_EQ(fifth.am, 0.f);
  CHECK_EQ(fifth.timbreMod, 0.f);
  CHECK_EQ(fifth.index, 0.f);
  CHECK_EQ(fifth.amSmoother.y, 0.f);

  // The cursor advanced by one: the displaced pointer, asked again, is new to the
  // table and takes slot 1, displacing p[1]; p[1] then takes slot 2. Every claim
  // resets the entry, smoother included.
  entry[1]->amSmoother.y = 0.75f;
  aalto2mod::OscState& back = aalto2mod::stateFor(p[0]);
  CHECK_EQ(&back, entry[1]);
  CHECK_EQ(back.osc, p[0]);
  CHECK_EQ(back.fm, 0.f);
  CHECK_EQ(back.index, 0.f);
  CHECK_EQ(back.amSmoother.y, 0.f);
  aalto2mod::OscState& one = aalto2mod::stateFor(p[1]);
  CHECK_EQ(&one, entry[2]);
  CHECK_EQ(one.osc, p[1]);

  // The entries that were not replaced keep their oscillators, and the table still
  // has 64 entries.
  CHECK_EQ(&aalto2mod::stateFor(p[64]), entry[0]);
  CHECK_EQ(&aalto2mod::stateFor(p[0]), entry[1]);
  CHECK_EQ(&aalto2mod::stateFor(p[1]), entry[2]);
  CHECK_EQ(&aalto2mod::stateFor(p[3]), entry[3]);
  CHECK_EQ(&aalto2mod::stateFor(p[63]), entry[63]);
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
size_t firstDifference(const float* a, const float* b, size_t count) {
  for (size_t i = 0; i < count; ++i) {
    if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) {
      return i;
    }
  }
  return count;
}

// Every float of the block a different, exactly representable, non-zero number: a
// float the gate leaves alone can never pass for one it zeroed, nor for its neighbour.
float patternAt(size_t i) {
  return static_cast<float>(i + 1) * 0.25f;
}

const int kOsc = 0;  // an address for the entry's owner; the gate never looks at it

// An entry at the full index knob, `fm` as given and the other two toggles on: the
// case where the gate has something to do, and where it must leave everything alone.
aalto2mod::OscState stateWithFm(float fm) {
  return aalto2mod::OscState{&kOsc, fm, 1.f, 1.f, aalto2mod::kIndexFullScale, {0.f}};
}

}  // namespace

TEST(fmGateCloses_only_when_fm_is_off) {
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
          return aalto2mod::OscState{&kOsc, fm, am, timbreMod, index, {0.f}};
        };
        CHECK(aalto2mod::fmGateCloses(state(0.f)));
        CHECK(aalto2mod::fmGateCloses(state(0.49f)));
        CHECK(!aalto2mod::fmGateCloses(state(0.5f)));
        CHECK(!aalto2mod::fmGateCloses(state(1.f)));
      }
    }
  }
}

TEST(applyFmGate_zeroes_only_the_index_row) {
  alignas(16) float block[kBlockFloats];
  alignas(16) float before[kBlockFloats];
  const auto fill = [&](float (&into)[kBlockFloats]) {
    for (size_t i = 0; i < kBlockFloats; ++i) {
      into[i] = patternAt(i);
    }
  };

  // ---- FM off: the index row is zero, and nothing else is touched -----------------
  fill(block);
  fill(before);
  aalto2mod::applyFmGate(stateWithFm(0.f), block);
  // Exactly +0.0 in every float of the index row, bit for bit.
  static const float kZeros[kFloatsPerRow] = {};
  CHECK_EQ(firstDifference(block + kIndexRow * kFloatsPerRow, kZeros, kFloatsPerRow),
           kFloatsPerRow);
  // The rows before it and after it, bit-identical to what they were.
  CHECK_EQ(firstDifference(block, before, kIndexRow * kFloatsPerRow),
           kIndexRow * kFloatsPerRow);
  CHECK_EQ(firstDifference(block + (kIndexRow + 1) * kFloatsPerRow,
                           before + (kIndexRow + 1) * kFloatsPerRow,
                           (kBlockRows - kIndexRow - 1) * kFloatsPerRow),
           (kBlockRows - kIndexRow - 1) * kFloatsPerRow);

  // ---- FM on: the whole block is what it was, index knob or not -------------------
  fill(block);
  fill(before);
  aalto2mod::applyFmGate(stateWithFm(1.f), block);
  CHECK_EQ(firstDifference(block, before, kBlockFloats), kBlockFloats);

  // ---- A null block is a no-op, closed or open ------------------------------------
  aalto2mod::applyFmGate(stateWithFm(0.f), nullptr);
  aalto2mod::applyFmGate(stateWithFm(1.f), nullptr);
}

// ---- The after-core hook ---------------------------------------------------------------------

namespace {

// The crossfade factor after `samples` ramp steps from `start` toward `target`, by
// the smoother's formula and in double: the reference the float code is held to.
double rampedTo(double start, double target, size_t samples) {
  double r = start;
  for (size_t i = 0; i < samples; ++i) {
    r += static_cast<double>(aalto2mod::kRampPerSample) * (target - r);
  }
  return r;
}

}  // namespace

// afterCore is the after-core hook body, and it reaches the state table through
// stateFor. That is why it is defined after the stateFor test and runs after it: when
// it starts, the table is full, and its oscillator takes a slot by replacement.
TEST(afterCore_runs_the_am_route_while_it_is_on_or_fading_out) {
  // The buffers of one core call: the carrier the core wrote, and the modulator it
  // kept. The modulated carrier is the carrier times the modulator.
  alignas(16) float carrier[kFloatsPerRow];
  alignas(16) float before[kFloatsPerRow];
  alignas(16) float mod[kFloatsPerRow];
  for (size_t i = 0; i < kFloatsPerRow; ++i) {
    mod[i] = -static_cast<float>(i + 1) * 0.125f;  // -0.125 … -8
  }

  // The oscillator, and the entry the hook will find for it. in7 and the frame are
  // null: the probe is off, and nothing else in the hook reads them.
  alignas(16) unsigned char oscStorage[16] = {};
  const void* const osc = oscStorage;
  aalto2mod::OscState& st = aalto2mod::stateFor(osc);
  CHECK_EQ(st.osc, osc);
  CHECK_EQ(st.amSmoother.y, 0.f);

  // One core call for the owner, its AM toggle at `am` and its index knob at `index`
  // (what refreshOscState would have read into the entry), over a fresh copy of the
  // carrier.
  const auto call = [&](float am, float index) {
    st.am = am;
    st.index = index;
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
      carrier[i] = patternAt(i);
    }
    std::memcpy(before, carrier, sizeof before);
    aalto2mod::afterCore(carrier, nullptr, mod, nullptr, osc);
  };
  // The hook left the carrier as the core wrote it.
  const auto untouched = [&] {
    CHECK_EQ(firstDifference(carrier, before, kFloatsPerRow), kFloatsPerRow);
  };
  // The hook wrote the block by the crossfade, carrier * ((1 - r) + r * mod), with r
  // one ramp step further per sample from `start` toward `target`.
  const auto crossfadedFrom = [&](double start, double target) {
    double r = start;
    for (size_t i = 0; i < kFloatsPerRow; ++i) {
      r += static_cast<double>(aalto2mod::kRampPerSample) * (target - r);
      const double expected = before[i] * ((1.0 - r) + r * mod[i]);
      // The float factor drifts from the double one by a few steps' rounding, and a
      // sample feels that in proportion to how far the crossfade can move it.
      const double swing = std::fabs(before[i] * (static_cast<double>(mod[i]) - 1.0));
      const double tolerance = 1e-5 * (1.0 + swing);
      CHECK_NEAR(carrier[i], expected, tolerance);
    }
  };
  const auto nearY = [&](double expected) {
    CHECK_NEAR(st.amSmoother.y, expected, 1e-6);
  };

  // ---- Off, with the whole index knob behind it, and nothing to fade out: untouched ---
  call(0.f, aalto2mod::kIndexFullScale);
  untouched();
  CHECK_EQ(st.amSmoother.y, 0.f);

  // ---- On, with the knob at zero: nothing to modulate, nothing touched ---------------
  call(1.f, 0.f);
  untouched();
  CHECK_EQ(st.amSmoother.y, 0.f);

  // ---- On, the knob full: the crossfade starts from zero and ramps toward 1 ----------
  call(1.f, aalto2mod::kIndexFullScale);
  crossfadedFrom(0.0, 1.0);
  nearY(rampedTo(0.0, 1.0, kFloatsPerRow));

  // ---- On, the knob at half: the crossfade now aims at half the depth ----------------
  const float yFull = st.amSmoother.y;
  call(1.f, aalto2mod::kIndexFullScale / 2);
  crossfadedFrom(yFull, 0.5);
  nearY(rampedTo(yFull, 0.5, kFloatsPerRow));
  const float yHalf = st.amSmoother.y;

  // ---- Switched off with the crossfade up: the route keeps running, back to dry. Not
  // cut off, which would leave the crossfade standing, and not left standing either. --
  call(0.f, aalto2mod::kIndexFullScale);
  crossfadedFrom(yHalf, 0.0);
  nearY(rampedTo(yHalf, 0.0, kFloatsPerRow));
  const float yFading = st.amSmoother.y;
  CHECK(yFading != 0.f);
  CHECK(yFading < yHalf);

  // ---- Still on, the knob down to zero: the same fade --------------------------------
  call(1.f, 0.f);
  crossfadedFrom(yFading, 0.0);
  nearY(rampedTo(yFading, 0.0, kFloatsPerRow));
  const float yLower = st.amSmoother.y;
  CHECK(yLower != 0.f);
  CHECK(yLower < yFading);

  // ---- The toggle's threshold: from half on the route is on, below half it is off ----
  call(0.5f, aalto2mod::kIndexFullScale);
  crossfadedFrom(yLower, 1.0);
  const float yRising = st.amSmoother.y;
  CHECK(yRising > yLower);
  call(0.49f, aalto2mod::kIndexFullScale);
  crossfadedFrom(yRising, 0.0);
  CHECK(st.amSmoother.y < yRising);

  // ---- The end of the fade with the toggle off: exactly zero, and from then on
  // nothing is written ---------------------------------------------------------------
  size_t calls = 0;
  while (st.amSmoother.y != 0.f && calls < 1000) {
    call(0.f, aalto2mod::kIndexFullScale);
    ++calls;
  }
  CHECK(calls < 1000);
  CHECK_EQ(st.amSmoother.y, 0.f);
  call(0.f, aalto2mod::kIndexFullScale);
  untouched();
  CHECK_EQ(st.amSmoother.y, 0.f);

  // ---- The same end with the toggle on and the knob at zero --------------------------
  for (size_t block = 0; block < 128; ++block) {
    call(1.f, aalto2mod::kIndexFullScale);
  }
  CHECK(st.amSmoother.y > 0.99f);
  calls = 0;
  while (st.amSmoother.y != 0.f && calls < 1000) {
    call(1.f, 0.f);
    ++calls;
  }
  CHECK(calls < 1000);
  CHECK_EQ(st.amSmoother.y, 0.f);
  call(1.f, 0.f);
  untouched();
}
