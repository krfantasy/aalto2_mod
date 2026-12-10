#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "dsp.hpp"

#include "dsp_facts.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

// The pure sample-processing functions of the AM and the timbre route, in the units
// the hooks pass them: one block is the kCoreBlockSamples of one processCore call, the
// crossfade factor runs from 0 (no modulation) to depth * enabled, and the smoother is
// the only thing a block inherits from the one before.

namespace {

constexpr size_t kBlock = static_cast<size_t>(aalto2mod::kCoreBlockSamples);
constexpr float kAttack = aalto2mod::kAttackPerSample;
constexpr float kRelease = aalto2mod::kReleasePerSample;
static_assert(kBlock == 64);

// The threshold the smoother snaps at, as the tests see it.
constexpr float kSnap = 1e-6f;

// The largest change one sample can make in the tests below: |carrier * mod - carrier|
// times one smoother step, and the attack is the faster of the two rates. carrier is 1
// and mod -1 or +1 where this is used, so it is 2 * kAttackPerSample; the margin is
// float rounding of the samples themselves.
constexpr float kMaxStep = 2.f * kAttack + 1e-6f;

// The first float where the two ranges of `count` floats differ, bit for bit, or
// `count` when they are identical. Float comparison is not enough here: -0.0 == 0.0,
// and two NaNs never compare equal.
size_t firstDifference(const float* a, const float* b, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (std::memcmp(&a[i], &b[i], sizeof(float)) != 0) {
            return i;
        }
    }
    return count;
}

float fromBits(uint32_t bits)
{
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

// A buffer no oscillator will ever write, but where a rewritten sample shows: every
// magnitude from the subnormal to the maximum, both zeros, both infinities, a NaN
// with a payload and, from index 10 on, plain values from -0.5 to 12.75, so below,
// inside and above the timbre knob's range of 0…1. A multiplication by exactly 1, the
// AM route's dry factor, leaves all of them alone bit for bit on this target. The
// timbre route's clamp leaves alone only what already lies in 0…1: it rewrites every
// negative zero, infinity, NaN and out-of-range value, so a sample it should not have
// written shows.
float awkwardAt(size_t i)
{
    switch (i) {
        case 0:
            return -0.0f;
        case 1:
            return 0.0f;
        case 2:
            return fromBits(0x00000001); // the smallest subnormal
        case 3:
            return std::numeric_limits<float>::denorm_min();
        case 4:
            return std::numeric_limits<float>::min();
        case 5:
            return std::numeric_limits<float>::max();
        case 6:
            return std::numeric_limits<float>::lowest();
        case 7:
            return std::numeric_limits<float>::infinity();
        case 8:
            return -std::numeric_limits<float>::infinity();
        case 9:
            return fromBits(0x7fc00001); // a quiet NaN with a payload
        default:
            return static_cast<float>(i) * 0.25f - 3.f; // -0.5 … 12.75
    }
}

// A modulator that turns "multiplied by the dry factor" into a visible change. At a
// crossfade factor of exactly 0 the factor reads (1 - 0) + 0 * mod, which is 1 for
// every finite mod but NaN where mod is an infinity or a NaN: a function that wrote
// every sample anyway would leave NaNs behind at those four. The timbre route has its
// clamp there instead, which turns them into 0 and 1.
float poisonAt(size_t i)
{
    switch (i) {
        case 10:
            return std::numeric_limits<float>::infinity();
        case 20:
            return -std::numeric_limits<float>::infinity();
        case 30:
            return fromBits(0x7fc12345); // NaN
        case 45:
            return fromBits(0xffc00001); // NaN
        default:
            return (i % 2 == 0) ? 2.f : -1.5f;
    }
}

// Fills both buffers with the patterns above.
void fillAwkward(float (&carrier)[kBlock], float (&mod)[kBlock])
{
    for (size_t i = 0; i < kBlock; ++i) {
        carrier[i] = awkwardAt(i);
        mod[i] = poisonAt(i);
    }
}

// The crossfade factor after `samples` steps from `start` toward `target`, by the
// smoother's formula and in double: the reference the float code is held to. Rising
// toward the target takes the attack rate, falling the release rate, and the direction
// never flips mid-ramp, so the rate chosen here from the start is the one that holds.
double referenceR(double start, double target, size_t samples)
{
    const double k = target > start ? static_cast<double>(kAttack)
                                    : static_cast<double>(kRelease);
    double r = start;
    for (size_t i = 0; i < samples; ++i) {
        r += k * (target - r);
    }
    return r;
}

// A block every sample of which is `value`.
void fillBlock(float (&block)[kBlock], float value)
{
    std::fill(block, block + kBlock, value);
}

} // namespace

TEST(depthFromIndex_is_linear_and_clamped)
{
    using aalto2mod::depthFromIndex;
    // The knob at zero, at half, at the full scale, and beyond either end.
    CHECK_EQ(depthFromIndex(0.f), 0.f);
    CHECK_EQ(depthFromIndex(5.5f), 0.5f);
    CHECK_EQ(depthFromIndex(11.f), 1.f);
    CHECK_EQ(depthFromIndex(20.f), 1.f);
    CHECK_EQ(depthFromIndex(-3.f), 0.f);

    // Linear in between, exactly where the quotient is representable: the quarter
    // points of the knob, and the full scale read from the measured facts.
    CHECK_EQ(depthFromIndex(2.75f), 0.25f);
    CHECK_EQ(depthFromIndex(8.25f), 0.75f);
    CHECK_EQ(depthFromIndex(aalto2mod::kIndexFullScale), 1.f);

    // The clamp begins at the ends: a hair beyond the knob's range stays at 0 or 1,
    // and so does a reading that is not a finite number at all.
    CHECK_EQ(depthFromIndex(aalto2mod::kIndexFullScale + 0.5f), 1.f);
    CHECK_EQ(depthFromIndex(-0.5f), 0.f);
    CHECK_EQ(depthFromIndex(std::numeric_limits<float>::infinity()), 1.f);
    CHECK_EQ(depthFromIndex(-std::numeric_limits<float>::infinity()), 0.f);
    // A NaN reading is below the knob, not a depth of its own. Passed on, it would make
    // a route's smoother NaN, and a NaN is never exactly 0, so the route would never
    // come to rest.
    CHECK_EQ(depthFromIndex(std::numeric_limits<float>::quiet_NaN()), 0.f);

    // Never below 0, never above 1, never backwards: all along the knob, in tenths.
    float previous = depthFromIndex(0.f);
    CHECK_EQ(previous, 0.f);
    for (int step = 2; step <= 110; ++step) {
        const float depth = depthFromIndex(static_cast<float>(step) * 0.1f);
        CHECK(depth >= 0.f);
        CHECK(depth <= 1.f);
        CHECK(depth >= previous);
        previous = depth;
    }
    CHECK_EQ(previous, 1.f);
}

TEST(applyAm_leaves_the_carrier_untouched_when_off)
{
    // Off, with the whole index knob behind it: it is the toggle alone that keeps the
    // route from the carrier.
    alignas(16) float carrier[kBlock];
    alignas(16) float before[kBlock];
    alignas(16) float mod[kBlock];
    fillAwkward(carrier, mod);
    std::memcpy(before, carrier, sizeof before);

    aalto2mod::Smoother s{0.f}; // fresh
    aalto2mod::applyAm(carrier, mod, 1.f, 0.f, s);
    CHECK_EQ(firstDifference(carrier, before, kBlock), kBlock);
    // A route that is off has nothing to fade back from.
    CHECK_EQ(s.y, 0.f);

    // The second block of the invocation, and with nothing to modulate either: every
    // bit as it was, again.
    aalto2mod::applyAm(carrier, mod, 0.f, 0.f, s);
    CHECK_EQ(firstDifference(carrier, before, kBlock), kBlock);
    CHECK_EQ(s.y, 0.f);
}

TEST(applyAm_at_full_depth_follows_the_crossfade)
{
    constexpr float kDry = 0.25f;
    constexpr float kMod = 0.5f;
    float modulation[kBlock];
    fillBlock(modulation, kMod);

    // depth 1, enabled 1: the crossfade goes all the way from the carrier to the
    // carrier times the modulator. Every block works on a fresh copy of the carrier, as
    // the core writes one before each of its calls; only the smoother carries over.
    aalto2mod::Smoother s{0.f};
    float last[kBlock];
    for (size_t block = 0; block < 128; ++block) {
        float carrier[kBlock];
        fillBlock(carrier, kDry);
        aalto2mod::applyAm(carrier, modulation, 1.f, 1.f, s);
        for (size_t i = 0; i < kBlock; ++i) {
            // Never past either end of the crossfade.
            CHECK(carrier[i] <= kDry);
            CHECK(carrier[i] >= kDry * kMod);
            // The first block, sample by sample, against the formula:
            // carrier * ((1 - r) + r * mod), r one attack step further per sample.
            if (block == 0) {
                const double r = referenceR(0.0, 1.0, i + 1);
                CHECK_NEAR(carrier[i], kDry * ((1.0 - r) + r * kMod), 1e-6);
            }
        }
        if (block == 127) {
            std::memcpy(last, carrier, sizeof last);
        }
    }
    // The last block is the modulated carrier, 0.25 * 0.5.
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], kDry * kMod, 1e-3);
    }

    // The depth is where the crossfade stops: at half the knob it ends halfway between
    // the carrier and the modulated carrier, 0.25 * (0.5 + 0.5 * 0.5).
    aalto2mod::Smoother half{0.f};
    for (size_t block = 0; block < 128; ++block) {
        float carrier[kBlock];
        fillBlock(carrier, kDry);
        aalto2mod::applyAm(carrier, modulation, 0.5f, 1.f, half);
        if (block == 127) {
            for (size_t i = 0; i < kBlock; ++i) {
                CHECK_NEAR(carrier[i], kDry * 0.75f, 1e-3);
            }
        }
    }
}

TEST(applyAm_ramps_instead_of_stepping)
{
    // carrier 1, mod -1, depth 1, enabled 1: the crossfade slides from the carrier, 1,
    // toward the modulated carrier, -1.
    float modulation[kBlock];
    fillBlock(modulation, -1.f);
    float carrier[kBlock];
    fillBlock(carrier, 1.f);

    aalto2mod::Smoother s{0.f};
    aalto2mod::applyAm(carrier, modulation, 1.f, 1.f, s);
    // The first sample has moved one attack step from the carrier, no further.
    CHECK_NEAR(carrier[0], 1.f - 2.f * kAttack, 1e-6);
    // A step would have written the modulated -1 at once.
    CHECK(carrier[0] > 0.9f);
    // And the block slides: every sample below the one before, and never by more than
    // one attack step's worth.
    for (size_t i = 1; i < kBlock; ++i) {
        CHECK(carrier[i] < carrier[i - 1]);
        CHECK(carrier[i - 1] - carrier[i] <= kMaxStep);
    }
    // After one block the crossfade has covered 1 - (1 - kAttack)^64, about 20 per cent.
    CHECK_NEAR(carrier[kBlock - 1], 1.0 - 2.0 * referenceR(0.0, 1.0, kBlock), 1e-5);

    // The same on the way back. Let the crossfade settle at 1 ...
    for (size_t block = 0; block < 128; ++block) {
        float settled[kBlock];
        fillBlock(settled, 1.f);
        aalto2mod::applyAm(settled, modulation, 1.f, 1.f, s);
    }
    CHECK(s.y > 0.9999f);
    CHECK(s.y <= 1.f);
    const double settledY = s.y;
    // ... then switch the route off over a buffer the core just wrote. Until this call
    // the route turned that buffer into 1 * ((1 - y) + y * -1); the sample it writes
    // now is one release step on from there, back toward the carrier.
    float release[kBlock];
    fillBlock(release, 1.f);
    aalto2mod::applyAm(release, modulation, 1.f, 0.f, s);
    const double beforeSwitch = 1.0 - 2.0 * settledY;
    CHECK_NEAR(release[0], 1.0 - 2.0 * referenceR(settledY, 0.0, 1), 1e-6);
    CHECK(release[0] > beforeSwitch);
    CHECK(release[0] - beforeSwitch <= kMaxStep);
    // And the block slides back: every sample above the one before, one step at a time.
    for (size_t i = 1; i < kBlock; ++i) {
        CHECK(release[i] > release[i - 1]);
        CHECK(release[i] - release[i - 1] <= kMaxStep);
    }

    // The fade back runs until the smoother is exactly zero, and from then on nothing
    // is written, whatever the modulator holds.
    float fading[kBlock];
    alignas(16) float mod[kBlock];
    size_t blocks = 1; // the block above
    while (s.y != 0.f && blocks < 1000) {
        ++blocks;
        fillBlock(fading, 1.f);
        aalto2mod::applyAm(fading, modulation, 1.f, 0.f, s);
    }
    CHECK_EQ(s.y, 0.f);
    CHECK(blocks < 1000);
    fillAwkward(fading, mod);
    alignas(16) float before[kBlock];
    std::memcpy(before, fading, sizeof before);
    aalto2mod::applyAm(fading, mod, 1.f, 0.f, s);
    CHECK_EQ(firstDifference(fading, before, kBlock), kBlock);
}

TEST(smoother_snaps_to_exactly_zero_at_zero_target)
{
    // From a non-zero y ...
    aalto2mod::Smoother s{0.f};
    for (size_t i = 0; i < 8192; ++i) {
        s.next(1.f);
    }
    CHECK(s.y > 0.99f);
    CHECK(s.y <= 1.f);

    // ... repeated next(0) reaches exactly 0. On the way every value is one release
    // step below the one before, and nothing at or above the threshold is cut off.
    const size_t kLimit = 20000;
    size_t calls = 0;
    float previous = s.y;
    bool oneStepAtATime = true;
    bool nothingCutOff = true;
    while (s.y != 0.f && calls < kLimit) {
        previous = s.y;
        const float y = s.next(0.f);
        ++calls;
        if (y != 0.f) {
            const double expected = referenceR(previous, 0.0, 1);
            // One release step down, and what next() returns is the smoother's value.
            oneStepAtATime = oneStepAtATime && y == s.y && y < previous &&
                             std::fabs(static_cast<double>(y) - expected) <= 1e-6 * expected;
            nothingCutOff = nothingCutOff && std::fabs(y) >= kSnap;
        }
    }
    CHECK_EQ(s.y, 0.f);
    CHECK(calls < kLimit);
    CHECK(oneStepAtATime);
    CHECK(nothingCutOff);
    // The last value before the zero was still above the threshold.
    CHECK(previous >= kSnap);
    // It took as long as the decay needs to fall below the threshold, to within a
    // step: log(1e-6) / log(1 - kReleasePerSample) steps, about 13,800 (144 ms).
    const double expected = std::ceil(
        std::log(static_cast<double>(kSnap)) / std::log(1.0 - static_cast<double>(kRelease))
    );
    CHECK(calls + 1 >= static_cast<size_t>(expected));
    CHECK(calls <= static_cast<size_t>(expected) + 1);

    // And it stays there.
    for (size_t i = 0; i < 1000; ++i) {
        CHECK_EQ(s.next(0.f), 0.f);
    }

    // A non-zero target never snaps, however small: the decay from 1 toward 1e-7 passes
    // through everything the zero target snaps away, and arrives there.
    aalto2mod::Smoother tiny{1.f};
    float lowest = 1.f;
    bool allPositive = true;
    for (size_t i = 0; i < 30000; ++i) {
        const float y = tiny.next(1e-7f);
        allPositive = allPositive && y > 0.f;
        lowest = std::min(lowest, y);
    }
    CHECK(allPositive);
    CHECK(lowest < kSnap);
    CHECK_NEAR(tiny.y, 1e-7f, 1e-9f);
}

TEST(applyAm_at_zero_depth_leaves_the_carrier_bit_identical)
{
    // On, but with the index knob at zero: there is nothing to modulate. The modulator
    // holds infinities and NaNs, which any write would spread into the carrier.
    alignas(16) float carrier[kBlock];
    alignas(16) float before[kBlock];
    alignas(16) float mod[kBlock];
    fillAwkward(carrier, mod);
    std::memcpy(before, carrier, sizeof before);

    const float depth = aalto2mod::depthFromIndex(0.f);
    CHECK_EQ(depth, 0.f);
    aalto2mod::Smoother s{0.f};
    aalto2mod::applyAm(carrier, mod, depth, 1.f, s);
    CHECK_EQ(firstDifference(carrier, before, kBlock), kBlock);
    CHECK_EQ(s.y, 0.f);

    // The second block of the invocation, same.
    aalto2mod::applyAm(carrier, mod, depth, 1.f, s);
    CHECK_EQ(firstDifference(carrier, before, kBlock), kBlock);
    CHECK_EQ(s.y, 0.f);
}

// ---- The timbre route ------------------------------------------------------------------------

namespace {

// The largest change one sample can make in the ramp test below: the modulator is 1
// there, so one attack step moves the fold amount by kAttackPerSample; the margin is
// float rounding.
constexpr float kMaxSwingStep = kAttack + 1e-6f;

// What the route makes of a timbre argument and a modulator sample at crossfade
// factor r, in double: the whole knob's range either way around the knob, and a clamp
// that sends everything below the range, and every NaN, to 0. The reference the float
// code is held to.
double referenceTimbre(double t, double mod, double r)
{
    const double v = t + r * mod;
    if (!(v > 0.0)) {
        return 0.0;
    }
    return v > 1.0 ? 1.0 : v;
}

} // namespace

TEST(applyTimbreMod_leaves_the_buffer_untouched_when_off)
{
    // Off, with the whole index knob behind it: the toggle alone keeps the route from
    // the timbre. The buffer holds what a write would change even by adding nothing:
    // a negative zero, values outside the knob's range, infinities and a NaN, all of
    // which the clamp maps elsewhere. The modulator holds infinities and NaNs.
    alignas(16) float timbre[kBlock];
    alignas(16) float before[kBlock];
    alignas(16) float mod[kBlock];
    fillAwkward(timbre, mod);
    std::memcpy(before, timbre, sizeof before);

    aalto2mod::Smoother s{0.f}; // fresh
    aalto2mod::applyTimbreMod(timbre, mod, 1.f, 0.f, s);
    CHECK_EQ(firstDifference(timbre, before, kBlock), kBlock);
    // A route that is off has nothing to fade back from.
    CHECK_EQ(s.y, 0.f);

    // The second block of the invocation, and with nothing to modulate either: every
    // bit as it was, again.
    aalto2mod::applyTimbreMod(timbre, mod, 0.f, 0.f, s);
    CHECK_EQ(firstDifference(timbre, before, kBlock), kBlock);
    CHECK_EQ(s.y, 0.f);
}

TEST(applyTimbreMod_sweeps_the_whole_range_at_full_depth)
{
    // At the full knob the modulator swings the fold amount by the knob's whole range
    // to either side of where the knob stands, t + r * mod: with the knob in the middle
    // a settled modulator of +1 ends past the top of the range, clamped at it, and one
    // of -1 past the bottom, clamped at that. Every block works on a fresh copy of the
    // buffer, as the resampler draws one before each core call; only the smoother
    // carries over.
    //
    // Runs 128 blocks over fresh buffers filled with 0.5, leaves the first and the last
    // block in `first` and `last`, and returns the smoother.
    const auto sweep = [&](float modValue, float depth, float (&first)[kBlock],
                           float (&last)[kBlock]) {
        aalto2mod::Smoother s{0.f};
        for (size_t block = 0; block < 128; ++block) {
            float timbre[kBlock];
            fillBlock(timbre, 0.5f);
            float mod[kBlock];
            fillBlock(mod, modValue);
            aalto2mod::applyTimbreMod(timbre, mod, depth, 1.f, s);
            if (block == 0) {
                std::memcpy(first, timbre, sizeof first);
            }
            std::memcpy(last, timbre, sizeof last);
        }
        return s.y;
    };

    float first[kBlock];
    float last[kBlock];

    // mod +1: the first block sample by sample, r one attack step further per sample,
    // still inside the range on the way up ...
    float y = sweep(1.f, 1.f, first, last);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK(first[i] <= 1.f);
        CHECK(first[i] >= 0.5f);
        CHECK_NEAR(first[i], 0.5 + referenceR(0.0, 1.0, i + 1), 1e-6);
    }
    // ... and the last block clamped at the top of the range.
    CHECK(y > 0.9999f);
    CHECK(y <= 1.f);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], 1.f, 1e-3);
    }

    // mod -1: the mirror image, clamped at the bottom of the range.
    y = sweep(-1.f, 1.f, first, last);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK(first[i] >= 0.f);
        CHECK(first[i] <= 0.5f);
        CHECK_NEAR(first[i], 0.5 - referenceR(0.0, 1.0, i + 1), 1e-6);
    }
    CHECK(y > 0.9999f);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], 0.f, 1e-3);
    }

    // The depth is the swing: at half the depth the sweep settles on the ends of the
    // range, at a quarter of it a quarter of the range from the knob.
    y = sweep(1.f, 0.5f, first, last);
    CHECK_NEAR(y, 0.5f, 1e-4f);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], 1.f, 1e-3);
    }
    y = sweep(-1.f, 0.5f, first, last);
    CHECK_NEAR(y, 0.5f, 1e-4f);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], 0.f, 1e-3);
    }
    y = sweep(1.f, 0.25f, first, last);
    CHECK_NEAR(y, 0.25f, 1e-4f);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], 0.75f, 1e-3);
    }
    y = sweep(-1.f, 0.25f, first, last);
    CHECK_NEAR(y, 0.25f, 1e-4f);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], 0.25f, 1e-3);
    }
}

TEST(applyTimbreMod_ramps_instead_of_stepping)
{
    // timbre 0, mod +1, depth 1, enabled 1: the fold amount slides from the bottom of
    // the range toward the top. The knob at 0, not at 0.5: at the full depth the
    // settled swing from 0.5 reaches past the top of the range, and there the clamp
    // would hold the settled and releasing blocks flat at 1, with no slide in them.
    float mod[kBlock];
    fillBlock(mod, 1.f);
    aalto2mod::Smoother s{0.f};
    float timbre[kBlock];
    fillBlock(timbre, 0.f);
    aalto2mod::applyTimbreMod(timbre, mod, 1.f, 1.f, s);
    // The first sample has moved one attack step's worth, no further.
    CHECK_NEAR(timbre[0], kAttack, 1e-6);
    // A step would have written the end of the swing at once.
    CHECK(timbre[0] < 0.02f);
    // And the block slides: every sample above the one before, and never by more than
    // one attack step's worth.
    for (size_t i = 1; i < kBlock; ++i) {
        CHECK(timbre[i] > timbre[i - 1]);
        CHECK(timbre[i] - timbre[i - 1] <= kMaxSwingStep);
    }
    // After one block the swing has covered 1 - (1 - kAttack)^64, about 20 per cent.
    CHECK_NEAR(timbre[kBlock - 1], referenceR(0.0, 1.0, kBlock), 1e-5);

    // The same on the way back. Let the swing settle at its full size ...
    for (size_t block = 0; block < 128; ++block) {
        float settled[kBlock];
        fillBlock(settled, 0.f);
        aalto2mod::applyTimbreMod(settled, mod, 1.f, 1.f, s);
    }
    CHECK(s.y > 0.9999f);
    CHECK(s.y <= 1.f);
    const double settledY = s.y;
    // ... then switch the route off over a buffer the resampler just drew. Until this
    // call the route turned that buffer into y itself; the sample it writes now is one
    // release step on from there, back toward the knob.
    float release[kBlock];
    fillBlock(release, 0.f);
    aalto2mod::applyTimbreMod(release, mod, 1.f, 0.f, s);
    const double beforeSwitch = settledY;
    CHECK_NEAR(release[0], referenceR(settledY, 0.0, 1), 1e-6);
    CHECK(release[0] < beforeSwitch);
    CHECK(beforeSwitch - release[0] <= kMaxSwingStep);
    // And the block slides back: every sample below the one before, one step at a time.
    for (size_t i = 1; i < kBlock; ++i) {
        CHECK(release[i] < release[i - 1]);
        CHECK(release[i - 1] - release[i] <= kMaxSwingStep);
    }

    // The fade back runs until the smoother is exactly zero, and from then on nothing is
    // written, whatever the modulator holds.
    float fading[kBlock];
    alignas(16) float poison[kBlock];
    size_t blocks = 1; // the block above
    while (s.y != 0.f && blocks < 1000) {
        ++blocks;
        fillBlock(fading, 0.f);
        aalto2mod::applyTimbreMod(fading, mod, 1.f, 0.f, s);
    }
    CHECK_EQ(s.y, 0.f);
    CHECK(blocks < 1000);
    fillAwkward(fading, poison);
    alignas(16) float before[kBlock];
    std::memcpy(before, fading, sizeof before);
    aalto2mod::applyTimbreMod(fading, poison, 1.f, 0.f, s);
    CHECK_EQ(firstDifference(fading, before, kBlock), kBlock);
}

TEST(applyTimbreMod_is_finite_at_extremes)
{
    // The knob at its minimum (0) and a hair above it, and arguments the knob cannot
    // give (5 and -1); a modulator at either end of its range, a NaN and both
    // infinities; the full knob.
    const float kInf = std::numeric_limits<float>::infinity();
    const float kNaN = std::numeric_limits<float>::quiet_NaN();
    for (float t : {0.f, 1e-30f, 5.f, -1.f}) {
        for (float modValue : {-1.f, 1.f, kNaN, kInf, -kInf}) {
            aalto2mod::Smoother s{0.f};
            float mod[kBlock];
            fillBlock(mod, modValue);

            // The first block, where the crossfade factor grows from one attack step to about
            // 20 per cent: every sample finite, inside the knob's range, and what the formula
            // makes of the two inputs.
            float first[kBlock];
            fillBlock(first, t);
            aalto2mod::applyTimbreMod(first, mod, 1.f, 1.f, s);
            for (size_t i = 0; i < kBlock; ++i) {
                CHECK(std::isfinite(first[i]));
                CHECK(first[i] >= 0.f);
                CHECK(first[i] <= 1.f);
                CHECK_NEAR(
                    first[i], referenceTimbre(t, modValue, referenceR(0.0, 1.0, i + 1)), 1e-6
                );
            }

            // A settled block, the swing at its full size: the same.
            for (size_t block = 1; block < 127; ++block) {
                float settled[kBlock];
                fillBlock(settled, t);
                aalto2mod::applyTimbreMod(settled, mod, 1.f, 1.f, s);
            }
            const double y = s.y;
            float last[kBlock];
            fillBlock(last, t);
            aalto2mod::applyTimbreMod(last, mod, 1.f, 1.f, s);
            for (size_t i = 0; i < kBlock; ++i) {
                CHECK(std::isfinite(last[i]));
                CHECK(last[i] >= 0.f);
                CHECK(last[i] <= 1.f);
                // The looser tolerance is the float smoother's stall: near its target the
                // per-sample increment falls below half an ulp and the value rests a few
                // millionths short of it, at about 0.999994, while the double reference
                // keeps creeping up, by about 4e-6 over a block. The first block above is
                // far from the target and needs no such room.
                CHECK_NEAR(last[i], referenceTimbre(t, modValue, referenceR(y, 1.0, i + 1)), 1e-5);
            }
        }
    }

    // The rule behind the NaN cases, on its own: a NaN result becomes exactly 0.
    float timbre[kBlock];
    fillBlock(timbre, 0.5f);
    float mod[kBlock];
    fillBlock(mod, kNaN);
    aalto2mod::Smoother s{0.f};
    aalto2mod::applyTimbreMod(timbre, mod, 1.f, 1.f, s);
    static const float kZeros[kBlock] = {};
    CHECK_EQ(firstDifference(timbre, kZeros, kBlock), kBlock);
}

TEST(applyTimbreMod_at_zero_depth_leaves_the_buffer_bit_identical)
{
    // On, but with the index knob at zero: there is nothing to modulate. The modulator
    // holds infinities and NaNs, which any write would turn into 0 and 1.
    alignas(16) float timbre[kBlock];
    alignas(16) float before[kBlock];
    alignas(16) float mod[kBlock];
    fillAwkward(timbre, mod);
    std::memcpy(before, timbre, sizeof before);

    const float depth = aalto2mod::depthFromIndex(0.f);
    CHECK_EQ(depth, 0.f);
    aalto2mod::Smoother s{0.f};
    aalto2mod::applyTimbreMod(timbre, mod, depth, 1.f, s);
    CHECK_EQ(firstDifference(timbre, before, kBlock), kBlock);
    CHECK_EQ(s.y, 0.f);

    // The second block of the invocation, same.
    aalto2mod::applyTimbreMod(timbre, mod, depth, 1.f, s);
    CHECK_EQ(firstDifference(timbre, before, kBlock), kBlock);
    CHECK_EQ(s.y, 0.f);
}
