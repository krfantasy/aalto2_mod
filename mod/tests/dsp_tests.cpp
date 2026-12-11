#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "dsp.hpp"

#include "dsp_facts.hpp"
#include "fake_api.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

// The pure sample-processing functions of the AM and the timbre route, in the units
// the hooks pass them: one block is the kCoreBlockSamples of one processCore call, the
// depth at each sample is depthFromIndex of one of the kHostSamplesPerCoreCall host
// samples of the index row the call draws on (each standing for the two core samples
// after it), the crossfade factor runs from 0 (no modulation) to that depth * enabled,
// and the vactrol is the only thing a block inherits from the one before.
//
// The vactrol's math is the fake table's reference implementation of the plugin's
// ml::Vactrol (fake_api.hpp). The routes run the plugin's own functions in production.
// The reference is held to the plugin's functions three ways below, each with numbers
// printed from inside the running plugin in the offline harness: what its calcCoeffs
// makes of a rate, what its process returns for a step and for a long fall, and how far
// its own vactrol on the oscillator's index row has moved after each core call, watched
// through the mod's FM gate. On top of that the float code is held to a
// double-precision reference of the same formulas.

namespace {

constexpr size_t kBlock = static_cast<size_t>(aalto2mod::kCoreBlockSamples);
static_assert(kBlock == 64);

// A 48 kHz host, the rate the offline harness runs at by default, and the core rate a
// route's vactrol is stepped at at that rate.
constexpr float kHostRate = 48000.f;
constexpr float kCoreRate = kHostRate * static_cast<float>(aalto2mod::kCoreCallsPerVoiceBlock);

// The threshold the vactrol snaps at, as the tests see it.
constexpr float kSnap = 1e-6f;

// The fake table, built once.
const aalto2mod::ml::Api& table()
{
    static const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    return api;
}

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

// A vactrol as an entry's is after the voice hook: as the plugin constructs it, tuned
// for the core rate of a `hostRate` host, which is how tuneVactrols tunes one
// (osc_state.hpp).
aalto2mod::Vactrol tuned(float hostRate)
{
    aalto2mod::Vactrol v{};
    v.rateScale = 1.f;
    v.oneOverRate = 1.f / (hostRate * static_cast<float>(aalto2mod::kCoreCallsPerVoiceBlock));
    table().vactrolCalcCoeffs(&v);
    return v;
}

// A vactrol as the plugin constructs it, tuned as AaltoOscillator::setSampleRate tunes
// its own: the store of `oneOverRate`, then calcCoeffs.
aalto2mod::Vactrol tunedFor(float oneOverRate)
{
    aalto2mod::Vactrol v{};
    v.rateScale = 1.f;
    v.oneOverRate = oneOverRate;
    table().vactrolCalcCoeffs(&v);
    return v;
}

// One step of the plugin's process in double, by the rates of the float `v`: the
// reference the float code is held to. Rising takes coefUp; falling takes coefDown
// blended toward coefScale as y falls below level.
double referenceStep(double y, double target, const aalto2mod::Vactrol& v)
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

// The value after `samples` steps from `start` toward `target`.
double referenceR(double start, double target, size_t samples, const aalto2mod::Vactrol& v)
{
    double y = start;
    for (size_t i = 0; i < samples; ++i) {
        y = referenceStep(y, target, v);
    }
    return y;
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

// A block every sample of which is `value`.
void fillBlock(float (&block)[kBlock], float value)
{
    std::fill(block, block + kBlock, value);
}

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
    // a route's vactrol NaN, and a NaN is never exactly 0, so the route would never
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

// ---- The vactrol ------------------------------------------------------------------------------

TEST(the_reference_vactrol_is_tuned_as_the_plugin_tunes_one)
{
    // The numbers are what the plugin's own calcCoeffs made in the offline harness,
    // for the oneOverRate the mod gives a route's vactrol at each host rate: printed
    // from inside the running plugin, to nine digits. The reference is held to them,
    // so that what the routes are tested against is the plugin's tuning.
    struct Rate {
        float host;
        float up;
        float down;
        float scale;
    };
    const Rate kRates[] = {
        {44100.f, 0.0569594987f, 0.00108553015f, 1.0855304e-05f},
        {48000.f, 0.0523359589f, 0.000997330993f, 9.97331063e-06f},
        {96000.f, 0.02617695f, 0.000498665555f, 4.98665531e-06f},
    };
    for (const Rate& rate : kRates) {
        const aalto2mod::Vactrol v = tuned(rate.host);
        // As the plugin constructs it, and tuned for the core rate.
        CHECK_EQ(v.rateScale, 1.f);
        CHECK_EQ(v.y, 0.f);
        CHECK_EQ(
            v.oneOverRate,
            1.f / (rate.host * static_cast<float>(aalto2mod::kCoreCallsPerVoiceBlock))
        );
        CHECK_NEAR(v.coefUp, rate.up, 1e-9f);
        CHECK_NEAR(v.coefDown, rate.down, 1e-12f);
        CHECK_NEAR(v.coefScale, rate.scale, 1e-13f);
        // What calcCoeffs stores beside them.
        CHECK_EQ(v.level, 0.5f);
        CHECK_EQ(v.two, 2.f);
    }

    // The plugin's own, for comparison: its oscillator's first vactrol as it stood in
    // the running plugin at three host rates, read from the oscillator itself at +0xe4
    // to +0xf0, to nine digits. The plugin steps its vactrol once per host sample and
    // tunes it for the host rate; a route steps its twice and tunes it for the core
    // rate. So a route's vactrol at 44.1, 48 or 96 kHz holds what the plugin's own
    // holds at twice that, as the last row here and the 48 kHz row above show.
    struct Plugin {
        float host;
        float oneOverRate;
        float up;
        float down;
        float scale;
    };
    const Plugin kPlugin[] = {
        {44100.f, 2.26757365e-05f, 0.113734052f, 0.00217105914f, 2.17106081e-05f},
        {48000.f, 2.08333331e-05f, 0.104528464f, 0.00199466082f, 1.99466213e-05f},
        {96000.f, 1.04166666e-05f, 0.0523359589f, 0.000997330993f, 9.97331063e-06f},
    };
    for (const Plugin& own : kPlugin) {
        const aalto2mod::Vactrol v = tunedFor(own.oneOverRate);
        CHECK_NEAR(v.coefUp, own.up, 1e-9f);
        CHECK_NEAR(v.coefDown, own.down, 1e-12f);
        CHECK_NEAR(v.coefScale, own.scale, 1e-13f);
        // And the same by the rate, which is 1 over the host's: the store and nothing
        // else.
        const aalto2mod::Vactrol byRate = tunedFor(1.f / own.host);
        CHECK_EQ(byRate.coefUp, v.coefUp);
        CHECK_EQ(byRate.coefDown, v.coefDown);
        CHECK_EQ(byRate.coefScale, v.coefScale);
    }
    // A route's vactrol at 48 kHz is the plugin's own at 96 kHz, number for number.
    const aalto2mod::Vactrol route = tuned(48000.f);
    CHECK_NEAR(route.coefUp, kPlugin[2].up, 1e-9f);
    CHECK_NEAR(route.coefDown, kPlugin[2].down, 1e-12f);
    CHECK_NEAR(route.coefScale, kPlugin[2].scale, 1e-13f);
}

TEST(the_fake_steps_as_the_plugins_process_did)
{
    // The plugin's own process, called from inside the running plugin in the offline
    // harness, on a vactrol tuned as the plugin tunes its own for a 48 kHz host, and
    // what it returned: to nine digits. The reference is held to the same numbers, bit
    // for bit: it is not merely like the plugin's step, it is the plugin's step.
    const aalto2mod::Vactrol v = tunedFor(1.f / kHostRate);

    // One step: from y toward x. Falling from above level, at it, and below it, where
    // the release slows as the cell darkens; rising from zero and from half.
    struct Probe {
        float y;
        float x;
        float got;
    };
    const Probe kProbes[] = {
        {1.f, 0.f, 0.998005331f},    {0.5f, 0.f, 0.499002665f},    {0.25f, 0.f, 0.24974817f},
        {0.05f, 0.f, 0.0499891303f}, {0.01f, 0.f, 0.00999940559f}, {0.f, 1.f, 0.104528464f},
        {0.5f, 0.75f, 0.526132107f}, {0.75f, 0.25f, 0.749002695f},
    };
    for (const Probe& probe : kProbes) {
        aalto2mod::Vactrol p = v;
        p.y = probe.y;
        CHECK_EQ(table().vactrolProcess(&p, probe.x), probe.got);
    }

    // The whole curve: a fall from 1 toward 0 and a rise from 0 toward 1, a step at a
    // time, read where the plugin's own were read.
    struct Point {
        size_t steps;
        float got;
    };
    const Point kFall[] = {
        {1, 0.998005331f},         {2, 0.996014655f},       {10, 0.980231524f},
        {64, 0.880042076f},        {128, 0.774473727f},     {348, 0.499156803f},
        {2312, 0.0999937728f},     {20336, 0.00999978278f}, {90086, 0.0010000011f},
        {427348, 9.99990789e-07f},
    };
    const Point kRise[] = {
        {1, 0.104528464f},  {2, 0.198130727f},  {10, 0.66847378f},   {21, 0.901579082f},
        {42, 0.990313292f}, {64, 0.999146283f}, {128, 0.999999285f},
    };
    // The fall does not snap here, as a route's does below 1e-6 (stepVactrol): it is
    // the plugin's function on its own, read to its last point.
    aalto2mod::Vactrol falling = v;
    falling.y = 1.f;
    size_t taken = 0;
    for (const Point& point : kFall) {
        while (taken < point.steps) {
            table().vactrolProcess(&falling, 0.f);
            ++taken;
        }
        CHECK_EQ(falling.y, point.got);
    }
    aalto2mod::Vactrol rising = v;
    taken = 0;
    for (const Point& point : kRise) {
        while (taken < point.steps) {
            table().vactrolProcess(&rising, 1.f);
            ++taken;
        }
        CHECK_EQ(rising.y, point.got);
    }
}

TEST(a_route_vactrol_moves_as_the_plugins_own_does)
{
    // The plugin's own vactrol on the index row, watched in the offline harness at a
    // 48 kHz host through the mod's FM gate: the gate hands the oscillator its index row
    // zeroed or whole, and inside the oscillator the vactrol smooths that before the
    // core. Read at the end of each of the first core calls after the switch, as the
    // last sample of the core's in7 over its settled value, to six digits. A core call
    // is 32 host samples, and the plugin's vactrol takes a step for each.
    //
    // in7 at the full index knob, in7 after the gate closed, call by call, and after it
    // opened. The first call of each pair belongs to one voice, the second to the next
    // block of that voice: four voices a block.
    constexpr float kSettled = 50.416648f;
    const float kClosing[] = {47.296137f, 44.368770f, 41.622590f,
                              39.046396f, 36.629636f, 34.362461f};
    const float kOpening[] = {48.943564f, 50.373625f, 50.415412f, 50.416626f};
    constexpr size_t kClosingCalls = sizeof kClosing / sizeof kClosing[0];
    constexpr size_t kOpeningCalls = sizeof kOpening / sizeof kOpening[0];

    // The plugin's own vactrol, as the reference makes it: tuned for the host rate, a
    // step a host sample. It is where in7 was, to the six digits in7 was read at.
    const auto plugin = [&](bool closing, size_t call) {
        aalto2mod::Vactrol v = tunedFor(1.f / kHostRate);
        v.y = closing ? 1.f : 0.f;
        for (size_t i = 0; i < 32 * call; ++i) {
            table().vactrolProcess(&v, closing ? 0.f : 1.f);
        }
        return static_cast<double>(v.y);
    };
    for (size_t call = 1; call <= kClosingCalls; ++call) {
        CHECK_NEAR(plugin(true, call), kClosing[call - 1] / kSettled, 1e-6);
    }
    for (size_t call = 1; call <= kOpeningCalls; ++call) {
        CHECK_NEAR(plugin(false, call), kOpening[call - 1] / kSettled, 1e-6);
    }

    // A route's vactrol: tuned for the core rate, a step a core sample, two for each of
    // the plugin's. At the end of the same core calls it has fallen as far as the
    // plugin's did, to within two parts in ten thousand; on the rise, which is over in
    // a millisecond, to within three parts in a thousand after the first call, two in
    // ten thousand after the second and one in a hundred thousand after the third.
    const auto route = [&](bool closing, size_t call) {
        aalto2mod::Vactrol v = tuned(kHostRate);
        v.y = closing ? 1.f : 0.f;
        for (size_t i = 0; i < 64 * call; ++i) {
            table().vactrolProcess(&v, closing ? 0.f : 1.f);
        }
        return static_cast<double>(v.y);
    };
    for (size_t call = 1; call <= kClosingCalls; ++call) {
        CHECK_NEAR(route(true, call), kClosing[call - 1] / kSettled, 2e-4);
    }
    const double kOpeningSlack[] = {3e-3, 2e-4, 1e-5, 1e-5};
    static_assert(sizeof kOpeningSlack / sizeof kOpeningSlack[0] == kOpeningCalls);
    for (size_t call = 1; call <= kOpeningCalls; ++call) {
        CHECK_NEAR(route(false, call), kOpening[call - 1] / kSettled, kOpeningSlack[call - 1]);
    }
}

TEST(the_vactrol_takes_the_same_time_at_every_rate)
{
    // The plugin's vactrol is tuned for the rate it is stepped at, and so is a route's.
    // A release from 1 to level, where it still runs at coefDown alone, takes so many
    // steps as the rate calls for: the same milliseconds at every host rate, to within
    // the rounding of a step, and at each of them about the 7 ms the curve gives.
    for (float host : {44100.f, 48000.f, 96000.f}) {
        const aalto2mod::Vactrol v = tuned(host);
        double y = 1.0;
        size_t steps = 0;
        while (y >= static_cast<double>(v.level)) {
            y = referenceStep(y, 0.0, v);
            ++steps;
        }
        CHECK_NEAR(static_cast<double>(steps) / (2.0 * host), 7.23e-3, 2e-5);
    }
}

TEST(the_vactrol_release_slows_as_it_dims)
{
    // The plugin's curve, from y 1 toward 0 at the core rate of a 48 kHz host. While
    // y is above level the release is an exponential of coefDown a step, and half of
    // it is gone in 7 ms. Below level the rate blends toward coefScale, a hundred
    // times slower, and the deeper it dims the slower it goes: -20 dB at 48 ms,
    // -40 dB at 0.42 s, -60 dB at 1.9 s, and below the snap at 8.9 s. An exponential
    // of one rate takes as long from the top to -20 dB as from there to -40 dB; this
    // one takes nearly eight times as long.
    const aalto2mod::Vactrol v = tuned(kHostRate);

    struct Landmark {
        double below; // the y the fall has to get under
        double ms;    // about when it does, in milliseconds at the core rate
        double slack; // give or take
    };
    const Landmark kLandmarks[] = {
        {0.5, 7.2, 0.1},      {0.1, 48.2, 0.5},      {0.01, 422.0, 3.0},
        {1e-3, 1880.0, 10.0}, {kSnap, 8900.0, 60.0},
    };
    constexpr size_t kCount = sizeof kLandmarks / sizeof kLandmarks[0];
    size_t expected[kCount] = {};

    // The double reference says when.
    double y = 1.0;
    size_t steps = 0;
    for (size_t i = 0; i < kCount; ++i) {
        while (y >= kLandmarks[i].below) {
            y = referenceStep(y, 0.0, v);
            ++steps;
        }
        expected[i] = steps;
        CHECK_NEAR(
            static_cast<double>(steps) * 1e3 / kCoreRate, kLandmarks[i].ms, kLandmarks[i].slack
        );
    }
    // Nearly eight times as long from -20 dB to -40 dB as from the top to -20 dB.
    CHECK(static_cast<double>(expected[2] - expected[1]) > 7.5 * static_cast<double>(expected[1]));

    // The float vactrol, through the route's own step, gets there at the same steps to
    // within a step in 500: the whole of the curve, fast part and slow, is the
    // plugin's and not only where it is fast.
    aalto2mod::Vactrol f = v;
    f.y = 1.f;
    size_t seen = 0;
    size_t i = 0;
    while (f.y != 0.f && i < kCount) {
        const float value = aalto2mod::stepVactrol(f, 0.f, table().vactrolProcess);
        ++seen;
        // A fall only, and never by a cut while it is still above the snap.
        if (value != 0.f) {
            CHECK(value < 1.f);
            CHECK(std::fabs(value) >= kSnap);
        }
        while (i < kCount && std::fabs(static_cast<double>(value)) < kLandmarks[i].below) {
            CHECK_NEAR(
                static_cast<double>(seen), static_cast<double>(expected[i]),
                static_cast<double>(expected[i]) / 500.0
            );
            ++i;
        }
    }
    CHECK_EQ(i, kCount);
    CHECK_EQ(f.y, 0.f);
}

TEST(stepVactrol_snaps_to_exactly_zero_at_zero_target)
{
    // From a non-zero y ...
    aalto2mod::Vactrol v = tuned(kHostRate);
    for (size_t i = 0; i < 8192; ++i) {
        aalto2mod::stepVactrol(v, 1.f, table().vactrolProcess);
    }
    CHECK(v.y > 0.99f);
    CHECK(v.y <= 1.f);

    // ... repeated steps toward 0 reach exactly 0. On the way every value is one
    // reference step below the one before, and nothing at or above the threshold is
    // cut off.
    const size_t kLimit = 1'000'000;
    size_t calls = 0;
    float previous = v.y;
    bool oneStepAtATime = true;
    bool nothingCutOff = true;
    while (v.y != 0.f && calls < kLimit) {
        previous = v.y;
        const float y = aalto2mod::stepVactrol(v, 0.f, table().vactrolProcess);
        ++calls;
        if (y != 0.f) {
            const double expected = referenceStep(previous, 0.0, v);
            // One step down, and what the step returns is the vactrol's value.
            oneStepAtATime = oneStepAtATime && y == v.y && y < previous &&
                             std::fabs(static_cast<double>(y) - expected) <= 1e-6 * expected;
            nothingCutOff = nothingCutOff && std::fabs(y) >= kSnap;
        }
    }
    CHECK_EQ(v.y, 0.f);
    CHECK(calls < kLimit);
    CHECK(oneStepAtATime);
    CHECK(nothingCutOff);
    // The last value before the zero was still above the threshold.
    CHECK(previous >= kSnap);
    // It took as long as the plugin's curve needs to fall below the threshold, about
    // 854,000 core samples, to within a step in 500.
    double y = 1.0;
    size_t expected = 0;
    while (y >= static_cast<double>(kSnap)) {
        y = referenceStep(y, 0.0, v);
        ++expected;
    }
    CHECK_NEAR(
        static_cast<double>(calls), static_cast<double>(expected),
        static_cast<double>(expected) / 500.0
    );

    // And it stays there.
    for (size_t i = 0; i < 1000; ++i) {
        CHECK_EQ(aalto2mod::stepVactrol(v, 0.f, table().vactrolProcess), 0.f);
    }

    // A non-zero target never snaps, however small: the fall from 1 toward 1e-7 passes
    // through everything the zero target snaps away, and arrives there.
    aalto2mod::Vactrol tiny = tuned(kHostRate);
    tiny.y = 1.f;
    float lowest = 1.f;
    bool allPositive = true;
    for (size_t i = 0; i < 2'000'000; ++i) {
        const float value = aalto2mod::stepVactrol(tiny, 1e-7f, table().vactrolProcess);
        allPositive = allPositive && value > 0.f;
        lowest = std::min(lowest, value);
    }
    CHECK(allPositive);
    CHECK(lowest < kSnap);
    CHECK_NEAR(tiny.y, 1e-7f, 1e-9f);
}

// ---- The depth of a route ---------------------------------------------------------------------

// The host samples of the index row that one core call of an invocation draws on.
constexpr size_t kIndexSamples = static_cast<size_t>(aalto2mod::kHostSamplesPerCoreCall);

// The index row of a half-block, standing at the depth `depth` from sample to sample:
// what the knob alone gives, as depthFromIndex reads it.
void fillIndex(float (&index)[kIndexSamples], float depth)
{
    for (float& sample : index) {
        sample = depth * aalto2mod::kIndexFullScale;
    }
}

TEST(the_index_row_of_a_core_call_is_half_a_block_of_host_samples)
{
    // The oscillator runs two core calls of kCoreBlockSamples samples over the 64 host
    // samples of a voice block, so one core call draws on half of the index row, and
    // each of its samples stands for two core samples. (That the half is half of the
    // row the plugin lays out is osc_state.hpp's to say, and osc_state_tests.cpp's.)
    static_assert(aalto2mod::kCoreCallsPerVoiceBlock == 2);
    static_assert(aalto2mod::kHostSamplesPerCoreCall == 32);
    static_assert(kIndexSamples == 32);
}

TEST(indexRowHasDepth_is_true_where_a_sample_gives_a_route_a_depth)
{
    float index[kIndexSamples];

    // The knob at zero, nothing patched: no depth anywhere.
    fillIndex(index, 0.f);
    CHECK(!aalto2mod::indexRowHasDepth(index));
    // The knob itself.
    fillIndex(index, 0.5f);
    CHECK(aalto2mod::indexRowHasDepth(index));
    // An envelope arriving: one host sample above zero is enough, wherever it is.
    for (size_t at : {size_t{0}, kIndexSamples / 2, kIndexSamples - 1}) {
        fillIndex(index, 0.f);
        index[at] = 1e-3f;
        CHECK(aalto2mod::indexRowHasDepth(index));
    }
    // What gives no depth: below the knob, and a reading that is not a number.
    const float kNaN = std::numeric_limits<float>::quiet_NaN();
    for (float dead : {-1.f, -std::numeric_limits<float>::infinity(), kNaN}) {
        fillIndex(index, dead);
        CHECK(!aalto2mod::indexRowHasDepth(index));
    }
    // A reading that is not a number beside one that is a depth: the depth counts.
    fillIndex(index, kNaN);
    index[kIndexSamples - 1] = 1.f;
    CHECK(aalto2mod::indexRowHasDepth(index));
}

// ---- The AM route -----------------------------------------------------------------------------

TEST(applyAm_leaves_the_carrier_untouched_when_off)
{
    // Off, with the whole index knob behind it: it is the toggle alone that keeps the
    // route from the carrier.
    alignas(16) float carrier[kBlock];
    alignas(16) float before[kBlock];
    alignas(16) float mod[kBlock];
    fillAwkward(carrier, mod);
    std::memcpy(before, carrier, sizeof before);
    float index[kIndexSamples];
    fillIndex(index, 1.f);

    aalto2mod::Vactrol v = tuned(kHostRate); // fresh
    aalto2mod::applyAm(carrier, mod, index, 0.f, v, table().vactrolProcess);
    CHECK_EQ(firstDifference(carrier, before, kBlock), kBlock);
    // A route that is off has nothing to fade back from.
    CHECK_EQ(v.y, 0.f);

    // The second block of the invocation, and with nothing to modulate either: every
    // bit as it was, again.
    fillIndex(index, 0.f);
    aalto2mod::applyAm(carrier, mod, index, 0.f, v, table().vactrolProcess);
    CHECK_EQ(firstDifference(carrier, before, kBlock), kBlock);
    CHECK_EQ(v.y, 0.f);
}

TEST(applyAm_at_full_depth_follows_the_crossfade)
{
    constexpr float kDry = 0.25f;
    constexpr float kMod = 0.5f;
    float modulation[kBlock];
    fillBlock(modulation, kMod);
    float index[kIndexSamples];
    fillIndex(index, 1.f);

    // depth 1, enabled 1: the crossfade goes all the way from the carrier to the
    // carrier times the modulator. Every block works on a fresh copy of the carrier, as
    // the core writes one before each of its calls; only the vactrol carries over.
    aalto2mod::Vactrol v = tuned(kHostRate);
    float last[kBlock];
    for (size_t block = 0; block < 128; ++block) {
        float carrier[kBlock];
        fillBlock(carrier, kDry);
        aalto2mod::applyAm(carrier, modulation, index, 1.f, v, table().vactrolProcess);
        for (size_t i = 0; i < kBlock; ++i) {
            // Never past either end of the crossfade.
            CHECK(carrier[i] <= kDry);
            CHECK(carrier[i] >= kDry * kMod);
            // The first block, sample by sample, against the formula:
            // carrier * ((1 - r) + r * mod), r one rise step further per sample.
            if (block == 0) {
                const double r = referenceR(0.0, 1.0, i + 1, v);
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
    aalto2mod::Vactrol half = tuned(kHostRate);
    fillIndex(index, 0.5f);
    for (size_t block = 0; block < 128; ++block) {
        float carrier[kBlock];
        fillBlock(carrier, kDry);
        aalto2mod::applyAm(carrier, modulation, index, 1.f, half, table().vactrolProcess);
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
    float index[kIndexSamples];
    fillIndex(index, 1.f);

    // A rise moves the crossfade by coefUp of what is left of the way, so no sample
    // moves the carrier by more than 2 * coefUp: the margin is float rounding.
    aalto2mod::Vactrol v = tuned(kHostRate);
    const float kMaxRiseStep = 2.f * v.coefUp + 1e-6f;
    aalto2mod::applyAm(carrier, modulation, index, 1.f, v, table().vactrolProcess);
    // The first sample has moved one rise step from the carrier, no further.
    CHECK_NEAR(carrier[0], 1.f - 2.f * v.coefUp, 1e-6);
    // A step would have written the modulated -1 at once.
    CHECK(carrier[0] > 0.89f);
    // And the block slides: every sample below the one before, and never by more than
    // one rise step's worth.
    for (size_t i = 1; i < kBlock; ++i) {
        CHECK(carrier[i] < carrier[i - 1]);
        CHECK(carrier[i - 1] - carrier[i] <= kMaxRiseStep);
    }
    // After one block the crossfade has covered 1 - (1 - coefUp)^64, about 97 per cent.
    CHECK_NEAR(carrier[kBlock - 1], 1.0 - 2.0 * referenceR(0.0, 1.0, kBlock, v), 1e-5);

    // The same on the way back. Let the crossfade settle at 1 ...
    for (size_t block = 0; block < 128; ++block) {
        float settled[kBlock];
        fillBlock(settled, 1.f);
        aalto2mod::applyAm(settled, modulation, index, 1.f, v, table().vactrolProcess);
    }
    CHECK(v.y > 0.9999f);
    CHECK(v.y <= 1.f);
    const double settledY = v.y;
    // ... then switch the route off over a buffer the core just wrote. Until this call
    // the route turned that buffer into 1 * ((1 - y) + y * -1); the sample it writes
    // now is one release step on from there, back toward the carrier. A release moves
    // the crossfade by no more than coefDown of itself, a fifth of what a rise may.
    float release[kBlock];
    fillBlock(release, 1.f);
    aalto2mod::applyAm(release, modulation, index, 0.f, v, table().vactrolProcess);
    const float kMaxFallStep = 2.f * v.coefDown + 1e-6f;
    const double beforeSwitch = 1.0 - 2.0 * settledY;
    CHECK_NEAR(release[0], 1.0 - 2.0 * referenceStep(settledY, 0.0, v), 1e-6);
    CHECK(release[0] > beforeSwitch);
    CHECK(release[0] - beforeSwitch <= kMaxFallStep);
    CHECK(kMaxFallStep < kMaxRiseStep / 20.f);
    // And the block slides back: every sample above the one before, one step at a time.
    for (size_t i = 1; i < kBlock; ++i) {
        CHECK(release[i] > release[i - 1]);
        CHECK(release[i] - release[i - 1] <= kMaxFallStep);
    }

    // The fade back runs until the vactrol is exactly zero — about 13,400 blocks, for
    // the plugin's curve — and from then on nothing is written, whatever the modulator
    // holds.
    float fading[kBlock];
    alignas(16) float mod[kBlock];
    size_t blocks = 1; // the block above
    while (v.y != 0.f && blocks < 20'000) {
        ++blocks;
        fillBlock(fading, 1.f);
        aalto2mod::applyAm(fading, modulation, index, 0.f, v, table().vactrolProcess);
    }
    CHECK_EQ(v.y, 0.f);
    CHECK(blocks > 10'000);
    CHECK(blocks < 20'000);
    fillAwkward(fading, mod);
    alignas(16) float before[kBlock];
    std::memcpy(before, fading, sizeof before);
    aalto2mod::applyAm(fading, mod, index, 0.f, v, table().vactrolProcess);
    CHECK_EQ(firstDifference(fading, before, kBlock), kBlock);
}

TEST(applyAm_follows_the_index_row_sample_by_sample)
{
    // carrier 1, mod 0, the route on: the crossfade slides from the carrier toward
    // silence, as far as r, and r aims at the depth of the index row at each sample.
    float silence[kBlock];
    fillBlock(silence, 0.f);
    float index[kIndexSamples];
    fillIndex(index, 0.f);

    // The row gives its full depth to the first two host samples and nothing after. Over
    // the two core samples each of them stands for, the crossfade rises toward the full
    // depth, four core samples long ...
    index[0] = index[1] = aalto2mod::kIndexFullScale;
    aalto2mod::Vactrol v = tuned(kHostRate);
    float carrier[kBlock];
    fillBlock(carrier, 1.f);
    aalto2mod::applyAm(carrier, silence, index, 1.f, v, table().vactrolProcess);
    for (size_t i = 0; i < 4; ++i) {
        CHECK_NEAR(carrier[i], 1.0 - referenceR(0.0, 1.0, i + 1, v), 1e-6);
    }
    // ... and turns back at the first core sample of the third host sample, one release
    // step on from where it stood.
    CHECK(carrier[4] > carrier[3]);
    CHECK_NEAR(carrier[4], 1.0 - referenceStep(referenceR(0.0, 1.0, 4, v), 0.0, v), 1e-6);
    // From there the row is at zero, and the crossfade eases back toward the carrier.
    for (size_t i = 5; i < kBlock; ++i) {
        CHECK(carrier[i] > carrier[i - 1]);
    }

    // The row as an envelope leaves it at the start of a note: nothing, then a rise. The
    // first 16 host samples are at zero and the rest at the full knob. While the row has
    // no depth the crossfade factor is exactly 0, and a sample is not written at all:
    // the first 32 core samples keep every bit ...
    float modulation[kBlock];
    fillAwkward(carrier, modulation);
    alignas(16) float before[kBlock];
    std::memcpy(before, carrier, sizeof before);
    fillIndex(index, 0.f);
    for (size_t i = kIndexSamples / 2; i < kIndexSamples; ++i) {
        index[i] = aalto2mod::kIndexFullScale;
    }
    aalto2mod::Vactrol late = tuned(kHostRate);
    aalto2mod::applyAm(carrier, modulation, index, 1.f, late, table().vactrolProcess);
    CHECK_EQ(firstDifference(carrier, before, kBlock / 2), kBlock / 2);
    CHECK(firstDifference(carrier, before, kBlock) < kBlock);

    // A cord can drive the row past the knob's end. The route takes the row as it takes
    // the knob, no deeper than full: at 20 the crossfade is the one at 11, bit for bit.
    constexpr float kPast = 20.f / aalto2mod::kIndexFullScale;
    float atFull[kBlock];
    float pastFull[kBlock];
    fillBlock(atFull, 0.5f);
    fillBlock(pastFull, 0.5f);
    aalto2mod::Vactrol full = tuned(kHostRate);
    aalto2mod::Vactrol past = tuned(kHostRate);
    fillIndex(index, 1.f);
    aalto2mod::applyAm(atFull, silence, index, 1.f, full, table().vactrolProcess);
    fillIndex(index, kPast);
    aalto2mod::applyAm(pastFull, silence, index, 1.f, past, table().vactrolProcess);
    CHECK_EQ(std::memcmp(atFull, pastFull, sizeof atFull), 0);
    CHECK_EQ(std::memcmp(&full, &past, sizeof full), 0);

    // A row the route can make nothing of, below the knob or not a number: no depth at
    // any sample, nothing written even by multiplying by 1, and nothing to fade.
    for (
        float dead :
        {-1.f, -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}
    ) {
        fillAwkward(carrier, modulation);
        std::memcpy(before, carrier, sizeof before);
        fillIndex(index, dead);
        aalto2mod::Vactrol dry = tuned(kHostRate);
        aalto2mod::applyAm(carrier, modulation, index, 1.f, dry, table().vactrolProcess);
        CHECK_EQ(firstDifference(carrier, before, kBlock), kBlock);
        CHECK_EQ(dry.y, 0.f);
    }
}

TEST(applyAm_at_zero_depth_leaves_the_carrier_bit_identical)
{
    // On, but with the index row at zero, the knob at zero and nothing patched: there is
    // nothing to modulate. The modulator holds infinities and NaNs, which any write
    // would spread into the carrier.
    alignas(16) float carrier[kBlock];
    alignas(16) float before[kBlock];
    alignas(16) float mod[kBlock];
    fillAwkward(carrier, mod);
    std::memcpy(before, carrier, sizeof before);

    const float depth = aalto2mod::depthFromIndex(0.f);
    CHECK_EQ(depth, 0.f);
    float index[kIndexSamples];
    fillIndex(index, depth);
    aalto2mod::Vactrol v = tuned(kHostRate);
    aalto2mod::applyAm(carrier, mod, index, 1.f, v, table().vactrolProcess);
    CHECK_EQ(firstDifference(carrier, before, kBlock), kBlock);
    CHECK_EQ(v.y, 0.f);

    // The second block of the invocation, same.
    aalto2mod::applyAm(carrier, mod, index, 1.f, v, table().vactrolProcess);
    CHECK_EQ(firstDifference(carrier, before, kBlock), kBlock);
    CHECK_EQ(v.y, 0.f);
}

// ---- The timbre route ------------------------------------------------------------------------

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
    float index[kIndexSamples];
    fillIndex(index, 1.f);

    aalto2mod::Vactrol v = tuned(kHostRate); // fresh
    aalto2mod::applyTimbreMod(timbre, mod, index, 0.f, v, table().vactrolProcess);
    CHECK_EQ(firstDifference(timbre, before, kBlock), kBlock);
    // A route that is off has nothing to fade back from.
    CHECK_EQ(v.y, 0.f);

    // The second block of the invocation, and with nothing to modulate either: every
    // bit as it was, again.
    fillIndex(index, 0.f);
    aalto2mod::applyTimbreMod(timbre, mod, index, 0.f, v, table().vactrolProcess);
    CHECK_EQ(firstDifference(timbre, before, kBlock), kBlock);
    CHECK_EQ(v.y, 0.f);
}

TEST(applyTimbreMod_sweeps_the_whole_range_at_full_depth)
{
    // At the full knob the modulator swings the fold amount by the knob's whole range
    // to either side of where the knob stands, t + r * mod: with the knob in the middle
    // a settled modulator of +1 ends past the top of the range, clamped at it, and one
    // of -1 past the bottom, clamped at that. Every block works on a fresh copy of the
    // buffer, as the resampler draws one before each core call; only the vactrol
    // carries over.
    //
    // Runs 128 blocks over fresh buffers filled with 0.5, leaves the first and the last
    // block in `first` and `last`, and returns the vactrol.
    const auto sweep = [&](float modValue, float depth, float (&first)[kBlock],
                           float (&last)[kBlock]) {
        aalto2mod::Vactrol v = tuned(kHostRate);
        float index[kIndexSamples];
        fillIndex(index, depth);
        for (size_t block = 0; block < 128; ++block) {
            float timbre[kBlock];
            fillBlock(timbre, 0.5f);
            float mod[kBlock];
            fillBlock(mod, modValue);
            aalto2mod::applyTimbreMod(timbre, mod, index, 1.f, v, table().vactrolProcess);
            if (block == 0) {
                std::memcpy(first, timbre, sizeof first);
            }
            std::memcpy(last, timbre, sizeof last);
        }
        return v;
    };

    float first[kBlock];
    float last[kBlock];

    // mod +1: the first block sample by sample, r one rise step further per sample,
    // which runs into the top of the range before the block is out ...
    aalto2mod::Vactrol v = sweep(1.f, 1.f, first, last);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK(first[i] <= 1.f);
        CHECK(first[i] >= 0.5f);
        CHECK_NEAR(first[i], referenceTimbre(0.5, 1.0, referenceR(0.0, 1.0, i + 1, v)), 1e-6);
    }
    // ... and the last block clamped at the top of the range.
    CHECK(v.y > 0.9999f);
    CHECK(v.y <= 1.f);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], 1.f, 1e-3);
    }

    // mod -1: the mirror image, clamped at the bottom of the range.
    v = sweep(-1.f, 1.f, first, last);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK(first[i] >= 0.f);
        CHECK(first[i] <= 0.5f);
        CHECK_NEAR(first[i], referenceTimbre(0.5, -1.0, referenceR(0.0, 1.0, i + 1, v)), 1e-6);
    }
    CHECK(v.y > 0.9999f);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], 0.f, 1e-3);
    }

    // The depth is the swing: at half the depth the sweep settles on the ends of the
    // range, at a quarter of it a quarter of the range from the knob.
    v = sweep(1.f, 0.5f, first, last);
    CHECK_NEAR(v.y, 0.5f, 1e-4f);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], 1.f, 1e-3);
    }
    v = sweep(-1.f, 0.5f, first, last);
    CHECK_NEAR(v.y, 0.5f, 1e-4f);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], 0.f, 1e-3);
    }
    v = sweep(1.f, 0.25f, first, last);
    CHECK_NEAR(v.y, 0.25f, 1e-4f);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], 0.75f, 1e-3);
    }
    v = sweep(-1.f, 0.25f, first, last);
    CHECK_NEAR(v.y, 0.25f, 1e-4f);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(last[i], 0.25f, 1e-3);
    }
}

TEST(applyTimbreMod_ramps_instead_of_stepping)
{
    // timbre 0, mod +1, depth 1, enabled 1: the fold amount slides from the bottom of
    // the range toward the top, as far as r itself. The knob at 0, not at 0.5: at the
    // full depth the settled swing from 0.5 reaches past the top of the range, and
    // there the clamp would hold the settled and releasing blocks flat at 1, with no
    // slide in them.
    float mod[kBlock];
    fillBlock(mod, 1.f);
    aalto2mod::Vactrol v = tuned(kHostRate);
    float index[kIndexSamples];
    fillIndex(index, 1.f);
    float timbre[kBlock];
    fillBlock(timbre, 0.f);
    aalto2mod::applyTimbreMod(timbre, mod, index, 1.f, v, table().vactrolProcess);
    // The first sample has moved one rise step, no further.
    CHECK_NEAR(timbre[0], v.coefUp, 1e-6);
    // A step would have written the end of the swing at once.
    CHECK(timbre[0] < 0.06f);
    // And the block slides: every sample above the one before, and never by more than
    // one rise step's worth.
    const float kMaxRiseStep = v.coefUp + 1e-6f;
    for (size_t i = 1; i < kBlock; ++i) {
        CHECK(timbre[i] > timbre[i - 1]);
        CHECK(timbre[i] - timbre[i - 1] <= kMaxRiseStep);
    }
    // After one block the swing has covered 1 - (1 - coefUp)^64, about 97 per cent.
    CHECK_NEAR(timbre[kBlock - 1], referenceR(0.0, 1.0, kBlock, v), 1e-5);

    // The same on the way back. Let the swing settle at its full size ...
    for (size_t block = 0; block < 128; ++block) {
        float settled[kBlock];
        fillBlock(settled, 0.f);
        aalto2mod::applyTimbreMod(settled, mod, index, 1.f, v, table().vactrolProcess);
    }
    CHECK(v.y > 0.9999f);
    CHECK(v.y <= 1.f);
    const double settledY = v.y;
    // ... then switch the route off over a buffer the resampler just drew. Until this
    // call the route turned that buffer into y itself; the sample it writes now is one
    // release step on from there, back toward the knob.
    float release[kBlock];
    fillBlock(release, 0.f);
    aalto2mod::applyTimbreMod(release, mod, index, 0.f, v, table().vactrolProcess);
    const float kMaxFallStep = v.coefDown + 1e-6f;
    const double beforeSwitch = settledY;
    CHECK_NEAR(release[0], referenceStep(settledY, 0.0, v), 1e-6);
    CHECK(release[0] < beforeSwitch);
    CHECK(beforeSwitch - release[0] <= kMaxFallStep);
    // And the block slides back: every sample below the one before, one step at a time.
    for (size_t i = 1; i < kBlock; ++i) {
        CHECK(release[i] < release[i - 1]);
        CHECK(release[i - 1] - release[i] <= kMaxFallStep);
    }

    // The fade back runs until the vactrol is exactly zero, and from then on nothing is
    // written, whatever the modulator holds.
    float fading[kBlock];
    alignas(16) float poison[kBlock];
    size_t blocks = 1; // the block above
    while (v.y != 0.f && blocks < 20'000) {
        ++blocks;
        fillBlock(fading, 0.f);
        aalto2mod::applyTimbreMod(fading, mod, index, 0.f, v, table().vactrolProcess);
    }
    CHECK_EQ(v.y, 0.f);
    CHECK(blocks > 10'000);
    CHECK(blocks < 20'000);
    fillAwkward(fading, poison);
    alignas(16) float before[kBlock];
    std::memcpy(before, fading, sizeof before);
    aalto2mod::applyTimbreMod(fading, poison, index, 0.f, v, table().vactrolProcess);
    CHECK_EQ(firstDifference(fading, before, kBlock), kBlock);
}

TEST(applyTimbreMod_follows_the_index_row_sample_by_sample)
{
    // timbre 0, mod +1, the route on: the fold amount slides up from the bottom of the
    // range as far as r, and r aims at the depth of the index row at each sample.
    float modulation[kBlock];
    fillBlock(modulation, 1.f);
    float index[kIndexSamples];
    fillIndex(index, 0.f);

    // The row gives its full depth to the first two host samples and nothing after. Over
    // the two core samples each of them stands for, the sweep rises toward the full
    // depth, four core samples long ...
    index[0] = index[1] = aalto2mod::kIndexFullScale;
    aalto2mod::Vactrol v = tuned(kHostRate);
    float timbre[kBlock];
    fillBlock(timbre, 0.f);
    aalto2mod::applyTimbreMod(timbre, modulation, index, 1.f, v, table().vactrolProcess);
    for (size_t i = 0; i < 4; ++i) {
        CHECK_NEAR(timbre[i], referenceR(0.0, 1.0, i + 1, v), 1e-6);
    }
    // ... and turns back at the first core sample of the third host sample, one release
    // step on from where it stood.
    CHECK(timbre[4] < timbre[3]);
    CHECK_NEAR(timbre[4], referenceStep(referenceR(0.0, 1.0, 4, v), 0.0, v), 1e-6);
    // From there the row is at zero, and the sweep eases back toward the knob.
    for (size_t i = 5; i < kBlock; ++i) {
        CHECK(timbre[i] < timbre[i - 1]);
    }

    // The row as an envelope leaves it at the start of a note: nothing, then a rise. The
    // first 16 host samples are at zero and the rest at the full knob. While the row has
    // no depth the sweep factor is exactly 0, and a sample is not written at all, not
    // even by adding nothing: the first 32 core samples keep every bit ...
    float mod[kBlock];
    fillAwkward(timbre, mod);
    alignas(16) float before[kBlock];
    std::memcpy(before, timbre, sizeof before);
    fillIndex(index, 0.f);
    for (size_t i = kIndexSamples / 2; i < kIndexSamples; ++i) {
        index[i] = aalto2mod::kIndexFullScale;
    }
    aalto2mod::Vactrol late = tuned(kHostRate);
    aalto2mod::applyTimbreMod(timbre, mod, index, 1.f, late, table().vactrolProcess);
    CHECK_EQ(firstDifference(timbre, before, kBlock / 2), kBlock / 2);
    CHECK(firstDifference(timbre, before, kBlock) < kBlock);

    // A cord can drive the row past the knob's end. The route takes the row as it takes
    // the knob, no deeper than full: at 20 the sweep is the one at 11, bit for bit.
    constexpr float kPast = 20.f / aalto2mod::kIndexFullScale;
    float atFull[kBlock];
    float pastFull[kBlock];
    fillBlock(atFull, 0.5f);
    fillBlock(pastFull, 0.5f);
    aalto2mod::Vactrol full = tuned(kHostRate);
    aalto2mod::Vactrol past = tuned(kHostRate);
    fillIndex(index, 1.f);
    aalto2mod::applyTimbreMod(atFull, modulation, index, 1.f, full, table().vactrolProcess);
    fillIndex(index, kPast);
    aalto2mod::applyTimbreMod(pastFull, modulation, index, 1.f, past, table().vactrolProcess);
    CHECK_EQ(std::memcmp(atFull, pastFull, sizeof atFull), 0);
    CHECK_EQ(std::memcmp(&full, &past, sizeof full), 0);

    // A row the route can make nothing of, below the knob or not a number: no depth at
    // any sample, nothing written that the clamp would show, and nothing to fade.
    for (
        float dead :
        {-1.f, -std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}
    ) {
        fillAwkward(timbre, mod);
        std::memcpy(before, timbre, sizeof before);
        fillIndex(index, dead);
        aalto2mod::Vactrol dry = tuned(kHostRate);
        aalto2mod::applyTimbreMod(timbre, mod, index, 1.f, dry, table().vactrolProcess);
        CHECK_EQ(firstDifference(timbre, before, kBlock), kBlock);
        CHECK_EQ(dry.y, 0.f);
    }
}

TEST(applyTimbreMod_is_finite_at_extremes)
{
    // The knob at its minimum (0) and a hair above it, and arguments the knob cannot
    // give (5 and -1); a modulator at either end of its range, a NaN and both
    // infinities; the full knob.
    const float kInf = std::numeric_limits<float>::infinity();
    const float kNaN = std::numeric_limits<float>::quiet_NaN();
    float index[kIndexSamples];
    fillIndex(index, 1.f);
    for (float t : {0.f, 1e-30f, 5.f, -1.f}) {
        for (float modValue : {-1.f, 1.f, kNaN, kInf, -kInf}) {
            aalto2mod::Vactrol v = tuned(kHostRate);
            float mod[kBlock];
            fillBlock(mod, modValue);

            // The first block, where the crossfade factor rises from one rise step to
            // about 97 per cent: every sample finite, inside the knob's range, and what
            // the formula makes of the two inputs.
            float first[kBlock];
            fillBlock(first, t);
            aalto2mod::applyTimbreMod(first, mod, index, 1.f, v, table().vactrolProcess);
            for (size_t i = 0; i < kBlock; ++i) {
                CHECK(std::isfinite(first[i]));
                CHECK(first[i] >= 0.f);
                CHECK(first[i] <= 1.f);
                CHECK_NEAR(
                    first[i], referenceTimbre(t, modValue, referenceR(0.0, 1.0, i + 1, v)), 1e-6
                );
            }

            // A settled block, the swing at its full size: the same.
            for (size_t block = 1; block < 127; ++block) {
                float settled[kBlock];
                fillBlock(settled, t);
                aalto2mod::applyTimbreMod(settled, mod, index, 1.f, v, table().vactrolProcess);
            }
            const double y = v.y;
            float last[kBlock];
            fillBlock(last, t);
            aalto2mod::applyTimbreMod(last, mod, index, 1.f, v, table().vactrolProcess);
            for (size_t i = 0; i < kBlock; ++i) {
                CHECK(std::isfinite(last[i]));
                CHECK(last[i] >= 0.f);
                CHECK(last[i] <= 1.f);
                // The looser tolerance is the float vactrol's stall: near its target the
                // per-step increment falls below half an ulp and the value rests a few
                // millionths short of it, while the double reference keeps creeping up,
                // by about 2e-6 over a block. The first block above is far from the
                // target and needs no such room.
                CHECK_NEAR(
                    last[i], referenceTimbre(t, modValue, referenceR(y, 1.0, i + 1, v)), 1e-5
                );
            }
        }
    }

    // The rule behind the NaN cases, on its own: a NaN result becomes exactly 0.
    float timbre[kBlock];
    fillBlock(timbre, 0.5f);
    float mod[kBlock];
    fillBlock(mod, kNaN);
    aalto2mod::Vactrol v = tuned(kHostRate);
    aalto2mod::applyTimbreMod(timbre, mod, index, 1.f, v, table().vactrolProcess);
    static const float kZeros[kBlock] = {};
    CHECK_EQ(firstDifference(timbre, kZeros, kBlock), kBlock);
}

TEST(applyTimbreMod_at_zero_depth_leaves_the_buffer_bit_identical)
{
    // On, but with the index row at zero, the knob at zero and nothing patched: there is
    // nothing to modulate. The modulator holds infinities and NaNs, which any write
    // would turn into 0 and 1.
    alignas(16) float timbre[kBlock];
    alignas(16) float before[kBlock];
    alignas(16) float mod[kBlock];
    fillAwkward(timbre, mod);
    std::memcpy(before, timbre, sizeof before);

    const float depth = aalto2mod::depthFromIndex(0.f);
    CHECK_EQ(depth, 0.f);
    float index[kIndexSamples];
    fillIndex(index, depth);
    aalto2mod::Vactrol v = tuned(kHostRate);
    aalto2mod::applyTimbreMod(timbre, mod, index, 1.f, v, table().vactrolProcess);
    CHECK_EQ(firstDifference(timbre, before, kBlock), kBlock);
    CHECK_EQ(v.y, 0.f);

    // The second block of the invocation, same.
    aalto2mod::applyTimbreMod(timbre, mod, index, 1.f, v, table().vactrolProcess);
    CHECK_EQ(firstDifference(timbre, before, kBlock), kBlock);
    CHECK_EQ(v.y, 0.f);
}
