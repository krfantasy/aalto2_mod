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
#include <type_traits>

using aalto2mod::Vactrol;
using aalto2mod::VactrolBlock;
using aalto2mod::kCoreBlockSamples;
using aalto2mod::kCoreCallsPerVoiceBlock;
using aalto2mod::kHostSamplesPerCoreCall;
using aalto2mod::kVactrolBlockSamples;

// The pure sample-processing functions of the AM and the timbre route, in the units the
// hooks pass them. A route's vactrol is run over a voice block, the kVactrolBlockSamples
// host samples of the oscillator's index row, once per block (stepRouteVactrol), each
// read as the route's mod depth, the index over the full knob: what comes back is that
// depth stepped through the plugin's ml::Vactrol. A core call, kCoreBlockSamples samples,
// then draws on kHostSamplesPerCoreCall of those values, each held for the
// kCoreCallsPerVoiceBlock core samples after its host sample, and each is the crossfade
// factor as it stands (depthFromIndex).
//
// The vactrol's math is the fake table's reference implementation of the plugin's
// ml::Vactrol (fake_api.hpp); the routes run the plugin's own functions in production.
// The reference is held to the plugin's with numbers printed from the plugin's own code,
// called in its pristine binary on 2026-12-13: what its calcCoeffs makes of a rate, and
// what its block form returns over whole rows of a route's depth — the rise, the release
// block by block, and the tail the release ends in. On top of that the float code is held
// to a double-precision reference of the same formulas.

namespace {

constexpr size_t kBlock = static_cast<size_t>(kCoreBlockSamples);      // one core call: 64
constexpr size_t kRow = static_cast<size_t>(kVactrolBlockSamples);     // one voice block: 64
constexpr size_t kHalf = static_cast<size_t>(kHostSamplesPerCoreCall); // half a block: 32

constexpr float kHostRate = 48000.f; // the rate the offline harness runs at by default
constexpr float kFull = aalto2mod::kIndexFullScale;

// Where the plugin's vactrol comes to rest on a depth of 1: the rise stops a hair short
// of its target, at 0.999999762, and never reaches it.
constexpr uint32_t kRestBits = 0x3f7ffffc;
// Where a release from there ends, 91.6 s on: the value below which the step no longer
// moves it, 3.512494731e-41.
constexpr uint32_t kTailBits = 0x000061ea;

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

uint32_t bitsOf(float value)
{
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

float fromBits(uint32_t bits)
{
    float value;
    std::memcpy(&value, &bits, sizeof value);
    return value;
}

// A vactrol as the plugin's oscillator keeps one: as the plugin constructs it, tuned for
// the host rate `rate` — the store of oneOverRate, then calcCoeffs — which is how
// tuneVactrols tunes a route's (osc_state.hpp).
Vactrol tuned(float rate)
{
    Vactrol v{};
    v.rateScale = 1.f;
    v.oneOverRate = 1.f / rate;
    table().vactrolCalcCoeffs(&v);
    return v;
}

// One step of the plugin's vactrol in double, by the rates of the float `v`: the
// reference the float code is held to. Rising takes coefUp; falling takes coefDown
// blended toward coefScale as y falls below level.
double referenceStep(double y, double target, const Vactrol& v)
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

// A route's vactrol over one voice block, as the hook does it: `row` fed to the block
// form through stepRouteVactrol, the result returned, and the vactrol left where its
// last step put it.
VactrolBlock step(Vactrol& v, bool enabled, const float* row)
{
    VactrolBlock block;
    aalto2mod::stepRouteVactrol(v, enabled, row, block, table().vactrolProcessBlock);
    return block;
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
// crossfade factor of exactly 0 a function that wrote every sample anyway would leave
// NaNs behind at the four poisoned samples; the timbre route's clamp would turn them
// into 0 and 1.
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

// An index row, all kVactrolBlockSamples host samples of it, at the reading `value`: the
// knob alone, in real units, as the oscillator is given it.
void fillRow(float (&row)[kRow], float value)
{
    std::fill(row, row + kRow, value);
}

// What the timbre route makes of a timbre argument and a modulator sample at crossfade
// factor r, in double: the whole knob's range either way around the knob, and a clamp
// that sends everything below the range, and every NaN, to 0.
double referenceTimbre(double t, double mod, double r)
{
    const double v = t + r * mod;
    if (!(v > 0.0)) {
        return 0.0;
    }
    return v > 1.0 ? 1.0 : v;
}

} // namespace

// ---- The block, the tuning and the step -------------------------------------------------------

TEST(a_vactrol_block_is_one_row_of_the_oscillator)
{
    // The block form steps a vactrol over a row: the 64 host samples of a voice block,
    // which its two core calls run over, two core samples to a host sample. And the
    // result is 256 bytes, 16 bytes aligned, as the plugin's paired stores need.
    static_assert(kVactrolBlockSamples == 64);
    static_assert(kVactrolBlockSamples == kHostSamplesPerCoreCall * kCoreCallsPerVoiceBlock);
    static_assert(kVactrolBlockSamples == kCoreBlockSamples);
    static_assert(sizeof(VactrolBlock) == kVactrolBlockSamples * sizeof(float));
    static_assert(alignof(VactrolBlock) == 16);
    static_assert(std::is_trivially_copyable_v<VactrolBlock>);
    static_assert(std::is_trivially_constructible_v<VactrolBlock>);
    // The vactrol itself: the plugin's 32 bytes.
    static_assert(sizeof(Vactrol) == 32);
}

TEST(the_fake_tunes_a_vactrol_as_the_plugin_does)
{
    // The plugin's own calcCoeffs, called in its pristine binary on a vactrol with
    // rateScale 1 and oneOverRate 1 over the host rate: all four floats, to nine
    // digits. A route's vactrol is tuned for the host rate, as the oscillator's own is
    // (it used to be tuned for twice it), and the fake is the plugin's, bit for bit.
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
        const Vactrol v = tuned(own.host);
        // As the plugin constructs it, and tuned for the host rate: the store and
        // nothing else.
        CHECK_EQ(v.rateScale, 1.f);
        CHECK_EQ(v.y, 0.f);
        CHECK_EQ(v.oneOverRate, own.oneOverRate);
        CHECK_EQ(bitsOf(v.coefUp), bitsOf(own.up));
        CHECK_EQ(bitsOf(v.coefDown), bitsOf(own.down));
        CHECK_EQ(bitsOf(v.coefScale), bitsOf(own.scale));
        // What calcCoeffs stores beside them.
        CHECK_EQ(v.level, 0.5f);
        CHECK_EQ(v.two, 2.f);
    }
}

TEST(the_fake_block_form_is_the_plugins_block_form)
{
    // The plugin's own block form, called in its pristine binary on a vactrol tuned as
    // above for 48 kHz: what it returned, to nine digits, every float as the plugin left
    // it. The fake is held to the same numbers, bit for bit: it is not merely like the
    // plugin's block form, it is the plugin's block form.
    const Vactrol v = tuned(kHostRate);
    float full[kRow];
    float zero[kRow];
    fillRow(full, kFull);
    fillRow(zero, 0.f);

    // A rise from zero toward the full depth, 1. The first block, where the table of
    // landmarks has it (the sample counted from one) ...
    Vactrol rising = v;
    VactrolBlock block = step(rising, true, full);
    struct At {
        size_t sample;
        float got;
    };
    const At kRise0[] = {
        {1, 0.104528464f},  {2, 0.198130727f},  {3, 0.281948894f},  {5, 0.424216866f},
        {10, 0.66847378f},  {20, 0.890090406f}, {21, 0.901579082f}, {31, 0.967370808f},
        {32, 0.970781505f}, {42, 0.990313292f}, {63, 0.999046624f}, {64, 0.999146283f},
    };
    for (const At& at : kRise0) {
        CHECK_EQ(bitsOf(block.samples[at.sample - 1]), bitsOf(at.got));
    }
    CHECK_EQ(rising.y, 0.999146283f);
    // ... the second ...
    block = step(rising, true, full);
    const At kRise1[] = {
        {100, 0.999983966f}, {126, 0.999999106f}, {127, 0.999999225f}, {128, 0.999999285f},
    };
    for (const At& at : kRise1) {
        CHECK_EQ(block.samples[at.sample - 65], at.got);
    }
    // ... and the third, where it comes to rest: its 136th sample overall is the last
    // the step still moves, and every sample after it is the resting value.
    block = step(rising, true, full);
    CHECK(block.samples[6] != block.samples[7]); // samples 135 and 136
    CHECK_EQ(bitsOf(block.samples[7]), kRestBits);
    for (size_t i = 8; i < kRow; ++i) {
        CHECK_EQ(bitsOf(block.samples[i]), kRestBits);
    }
    CHECK_EQ(bitsOf(rising.y), kRestBits);
    CHECK_EQ(rising.y, 0.999999762f);
    // The fourth and the blocks after: the resting value throughout.
    for (size_t b = 0; b < 6; ++b) {
        block = step(rising, true, full);
        for (size_t i = 0; i < kRow; ++i) {
            CHECK_EQ(bitsOf(block.samples[i]), kRestBits);
        }
    }

    // A release from there, zeros fed: block by block, the first, the 32nd and the last
    // sample of each. While the value is above level, 0.5, the fall is an exponential of
    // about 10 ms, and the depth is under half at the end of the fifth block; from there
    // down it slows, and the deeper it dims the slower it goes.
    Vactrol releasing = rising;
    struct Landmark {
        size_t block;
        float first;
        float middle;
        float last;
    };
    const Landmark kRelease[] = {
        {0, 0.998005092f, 0.938105345f, 0.880041897f},
        {1, 0.878286541f, 0.825571954f, 0.774473608f},
        {2, 0.772928774f, 0.726537883f, 0.681569159f},
        {3, 0.680209637f, 0.639383793f, 0.599809468f},
        {4, 0.598613024f, 0.562684596f, 0.527857482f},
        {5, 0.526804566f, 0.495204359f, 0.465695918f},
        {6, 0.464830101f, 0.439493299f, 0.416070253f},
        {7, 0.415378243f, 0.395006508f, 0.375962585f},
        {8, 0.375396848f, 0.358661175f, 0.342873424f},
        {9, 0.342402279f, 0.328408927f, 0.315107912f},
        {10, 0.314709485f, 0.302835554f, 0.291476786f},
        {15, 0.223858774f, 0.217748895f, 0.211778671f},
        {16, 0.211597309f, 0.20612368f, 0.200759619f},
        {17, 0.200596437f, 0.1956646f, 0.190818846f},
        {18, 0.190671235f, 0.186204523f, 0.181805432f},
        {19, 0.181671262f, 0.177606791f, 0.173595339f},
        {23, 0.152742565f, 0.149845064f, 0.146965444f},
        {24, 0.146877214f, 0.144192711f, 0.141520992f},
        {25, 0.141439065f, 0.138944834f, 0.136459321f},
        {35, 0.10302759f, 0.101681136f, 0.100326851f},
        {36, 0.100285098f, 0.0990073457f, 0.0977212861f},
        {37, 0.0976816192f, 0.0964674279f, 0.0952445716f},
        {40, 0.0906070024f, 0.0895574391f, 0.0884985626f},
        {41, 0.088465862f, 0.0874637887f, 0.0864522979f},
        {42, 0.0864210576f, 0.0854633152f, 0.0844960883f},
        {53, 0.0687955245f, 0.0681787804f, 0.0675532073f},
        {54, 0.0675338358f, 0.0669386238f, 0.0663347542f},
        {55, 0.0663160533f, 0.0657413006f, 0.0651580021f},
        {100, 0.0361259989f, 0.0359447002f, 0.0357593447f},
        {335, 0.00937702041f, 0.00936048105f, 0.00934345648f},
        {336, 0.00934292562f, 0.00932648405f, 0.00930956285f},
        {337, 0.00930903479f, 0.00929269195f, 0.0092758704f},
        {1000, 0.00194548524f, 0.00194381969f, 0.00194210233f},
        {1499, 0.000870850985f, 0.000870219432f, 0.000869568787f},
        {1500, 0.000869548472f, 0.000868918723f, 0.00086826866f},
        {2000, 0.000424780214f, 0.000424495549f, 0.000424202182f},
    };
    constexpr size_t kReleaseCount = sizeof kRelease / sizeof kRelease[0];
    size_t next = 0;
    for (size_t b = 0; next < kReleaseCount; ++b) {
        block = step(releasing, true, zero);
        if (b != kRelease[next].block) {
            continue;
        }
        CHECK_EQ(block.samples[0], kRelease[next].first);
        CHECK_EQ(block.samples[31], kRelease[next].middle);
        CHECK_EQ(block.samples[63], kRelease[next].last);
        // The vactrol is where its last step left it.
        CHECK_EQ(releasing.y, kRelease[next].last);
        // And the fall only ever goes down.
        for (size_t i = 1; i < kRow; ++i) {
            CHECK(block.samples[i] < block.samples[i - 1]);
        }
        ++next;
    }

    // The same release, read sample by sample where it crosses the round levels: the
    // sample before each crossing, and the sample of it.
    Vactrol crossing = rising;
    const At kCrossings[] = {
        {52, 0.901382089f},         {53, 0.899584115f},         {144, 0.750122964f},
        {145, 0.748626709f},        {347, 0.500154436f},        {348, 0.499156803f},
        {845, 0.250079215f},        {846, 0.249827236f},        {2311, 0.100035287f},
        {2312, 0.0999937728f},      {4665, 0.0500034653f},      {4666, 0.0499925911f},
        {20335, 0.010000377f},      {20336, 0.00999978278f},    {90086, 0.0010000011f},
        {90087, 0.00099997723f},    {197448, 0.000100000383f},  {197449, 9.99983458e-05f},
    };
    constexpr size_t kCrossingsCount = sizeof kCrossings / sizeof kCrossings[0];
    next = 0;
    for (size_t b = 0; next < kCrossingsCount; ++b) {
        block = step(crossing, true, zero);
        while (next < kCrossingsCount && (kCrossings[next].sample - 1) / kRow == b) {
            CHECK_EQ(block.samples[(kCrossings[next].sample - 1) % kRow], kCrossings[next].got);
            ++next;
        }
    }
}

TEST(the_vactrol_takes_the_same_time_at_every_rate)
{
    // A route's vactrol is tuned for the rate it is stepped at, the host's, and stepped
    // once per host sample, as the oscillator's own. So in time it moves the same at
    // every rate. The plugin's own block form, on a release from the resting value, at
    // 44.1, 48 and 96 kHz: under half at samples 319, 348 and 695 — 7.23, 7.25 and
    // 7.24 ms — and under a tenth at 2124, 2312 and 4626: 48.2 ms at each.
    struct Rate {
        float host;
        size_t underHalf;
        size_t underTenth;
    };
    const Rate kRates[] = {
        {44100.f, 319, 2124},
        {48000.f, 348, 2312},
        {96000.f, 695, 4626},
    };
    float zero[kRow];
    fillRow(zero, 0.f);
    for (const Rate& rate : kRates) {
        Vactrol v = tuned(rate.host);
        v.y = fromBits(kRestBits);
        size_t samples = 0;
        size_t underHalf = 0;
        size_t underTenth = 0;
        while (underTenth == 0) {
            const VactrolBlock block = step(v, true, zero);
            for (size_t i = 0; i < kRow && underTenth == 0; ++i) {
                ++samples;
                if (underHalf == 0 && block.samples[i] < 0.5f) {
                    underHalf = samples;
                }
                if (block.samples[i] < 0.1f) {
                    underTenth = samples;
                }
            }
        }
        CHECK_EQ(underHalf, rate.underHalf);
        CHECK_EQ(underTenth, rate.underTenth);
    }
}

// ---- The depth of a route ---------------------------------------------------------------------

TEST(depthFromIndex_is_the_mod_depth_of_a_route)
{
    using aalto2mod::depthFromIndex;
    const float kInf = std::numeric_limits<float>::infinity();
    const float kNaN = std::numeric_limits<float>::quiet_NaN();

    // Zero and below, and anything that is not a number: no depth. A NaN is never
    // exactly 0, so were it a depth a route would never come to rest.
    CHECK_EQ(bitsOf(depthFromIndex(0.f)), 0u);
    CHECK_EQ(bitsOf(depthFromIndex(-0.0f)), 0u);
    CHECK_EQ(depthFromIndex(-3.f), 0.f);
    CHECK_EQ(depthFromIndex(-kInf), 0.f);
    CHECK_EQ(depthFromIndex(kNaN), 0.f);

    // The knob's own scale, 0…11, as 0…1: half the knob is half depth.
    CHECK_EQ(depthFromIndex(1.1f), 0.1f);
    CHECK_EQ(depthFromIndex(2.75f), 0.25f);
    CHECK_EQ(depthFromIndex(5.5f), 0.5f);
    CHECK_EQ(depthFromIndex(8.25f), 0.75f);
    CHECK_EQ(depthFromIndex(kFull), 1.f);

    // Past the full knob the depth stays at 1: a cord can drive the row to 20, where
    // the knob's own range ends at 11, and nothing sweeps further than at 11.
    CHECK_EQ(depthFromIndex(11.5f), 1.f);
    CHECK_EQ(depthFromIndex(20.f), 1.f);
    CHECK_EQ(depthFromIndex(kInf), 1.f);

    // Never below 0, never above 1, never backwards: all along the knob, in tenths.
    float previous = depthFromIndex(0.f);
    CHECK_EQ(previous, 0.f);
    for (int step = 1; step <= 110; ++step) {
        const float depth = depthFromIndex(static_cast<float>(step) * 0.1f);
        CHECK(depth >= 0.f);
        CHECK(depth <= 1.f);
        CHECK(depth >= previous);
        previous = depth;
    }
    CHECK_EQ(previous, 1.f);
}

TEST(stepRouteVactrol_feeds_the_vactrol_the_depth_of_the_row)
{
    const Vactrol v = tuned(kHostRate);
    // A row with everything a patch can put there, from the knob's bottom to the 20 a
    // cord can drive it to.
    float row[kRow];
    for (size_t i = 0; i < kRow; ++i) {
        row[i] = 20.f * static_cast<float>(i) / 63.f;
    }

    // With the route on, the block form gets each reading as the route's mod depth: the
    // index over the full knob, held at 1 from the full knob on. The route's block and
    // vactrol are the block form's own over those, bit for bit.
    float fed[kRow];
    for (size_t i = 0; i < kRow; ++i) {
        fed[i] = aalto2mod::depthFromIndex(row[i]);
    }
    Vactrol route = v;
    Vactrol own = v;
    const VactrolBlock block = step(route, true, row);
    const VactrolBlock direct = table().vactrolProcessBlock(&own, fed);
    CHECK_EQ(std::memcmp(&block, &direct, sizeof block), 0);
    CHECK_EQ(std::memcmp(&route, &own, sizeof route), 0);

    // So the vactrol follows the depth of the row, never deeper than 1, and the block is
    // what the reference makes of that depth, step by step.
    CHECK(route.y > 0.98f);
    CHECK(route.y <= 1.f);
    double y = 0.0;
    for (size_t i = 0; i < kRow; ++i) {
        y = referenceStep(y, fed[i], v);
        CHECK_NEAR(block.samples[i], y, 1e-5 * std::max(1.0, y));
    }
    CHECK_NEAR(route.y, y, 1e-5);
}

TEST(stepRouteVactrol_feeds_the_vactrol_zeros_while_the_route_is_off)
{
    const Vactrol v = tuned(kHostRate);
    float row[kRow];
    fillRow(row, kFull);

    // A route settled on the full depth, then switched off over a row that still stands
    // at the full knob: the row is not its to follow. It is fed zeros, as the FM gate
    // feeds the oscillator's own when FM is off, and it releases. The block is the block
    // form's over a row of zeros, bit for bit.
    Vactrol settled = v;
    for (size_t b = 0; b < 4; ++b) {
        step(settled, true, row);
    }
    CHECK_EQ(bitsOf(settled.y), kRestBits);
    Vactrol route = settled;
    Vactrol own = settled;
    const VactrolBlock block = step(route, false, row);
    float zero[kRow];
    fillRow(zero, 0.f);
    const VactrolBlock direct = table().vactrolProcessBlock(&own, zero);
    CHECK_EQ(std::memcmp(&block, &direct, sizeof block), 0);
    CHECK_EQ(std::memcmp(&route, &own, sizeof route), 0);
    // The plugin's own first block of that release.
    CHECK_EQ(block.samples[0], 0.998005092f);
    CHECK_EQ(block.samples[31], 0.938105345f);
    CHECK_EQ(block.samples[63], 0.880041897f);
}

TEST(stepRouteVactrol_keeps_a_nan_and_a_negative_from_the_vactrol)
{
    const Vactrol v = tuned(kHostRate);
    const float kNaN = std::numeric_limits<float>::quiet_NaN();
    // A row with readings the plugin would never lay out, between readings that count:
    // below the knob, and not numbers at all.
    float row[kRow];
    for (size_t i = 0; i < kRow; ++i) {
        row[i] = (i % 2 == 0) ? 5.5f : 1.f;
    }
    row[1] = -5.f;
    row[3] = -std::numeric_limits<float>::infinity();
    row[5] = -0.0f;
    row[7] = kNaN;
    row[9] = fromBits(0xffc00001); // a NaN with a payload

    // The route hands the block form the row read as depth, those as no depth. The
    // plugin's rows are held at 0 from below, so on what the plugin produces this is the
    // row as the patch leaves it; it is here for a NaN, which the plugin's own step makes
    // the vactrol's value for good.
    float fed[kRow];
    for (size_t i = 0; i < kRow; ++i) {
        fed[i] = aalto2mod::depthFromIndex(row[i]);
    }
    Vactrol route = v;
    Vactrol own = v;
    const VactrolBlock block = step(route, true, row);
    const VactrolBlock direct = table().vactrolProcessBlock(&own, fed);
    CHECK_EQ(std::memcmp(&block, &direct, sizeof block), 0);
    CHECK_EQ(std::memcmp(&route, &own, sizeof route), 0);
    for (size_t i = 0; i < kRow; ++i) {
        CHECK(std::isfinite(block.samples[i]));
    }
    CHECK(std::isfinite(route.y));

    // What the plugin's own block form makes of an unguarded row, measured, to nine
    // digits: from 11, a row of -5, then a row of -5 with a NaN at its 31st sample. The
    // block is finite up to the sample before, NaN from that sample on, and a clean row
    // after does not get the vactrol back. A route fed that way would be NaN for good:
    // its factor never exactly 0, its carrier NaN.
    Vactrol poisoned = v;
    poisoned.y = 11.f;
    float below[kRow];
    fillRow(below, -5.f);
    VactrolBlock bad = table().vactrolProcessBlock(&poisoned, below);
    CHECK_EQ(bad.samples[kRow - 1], 9.08067322f);
    bad = {};
    below[30] = kNaN;
    bad = table().vactrolProcessBlock(&poisoned, below);
    CHECK_EQ(bad.samples[29], 8.26200676f);
    CHECK(std::isnan(bad.samples[30]));
    CHECK(std::isnan(bad.samples[kRow - 1]));
    fillRow(below, kFull);
    const VactrolBlock after = table().vactrolProcessBlock(&poisoned, below);
    CHECK(std::isnan(after.samples[kRow - 1]));
}

TEST(stepRouteVactrol_leaves_a_vactrol_at_zero_at_zero)
{
    // A fresh route over a row at zero — the knob at zero and nothing patched — or
    // switched off over any row: nothing moves, and the block is exactly zeros, twice
    // over.
    float zero[kRow];
    float full[kRow];
    fillRow(zero, 0.f);
    fillRow(full, kFull);
    for (bool enabled : {true, false}) {
        Vactrol route = tuned(kHostRate);
        const float* row = enabled ? zero : full;
        for (size_t b = 0; b < 2; ++b) {
            const VactrolBlock block = step(route, enabled, row);
            for (size_t i = 0; i < kRow; ++i) {
                CHECK_EQ(bitsOf(block.samples[i]), 0u);
            }
            CHECK_EQ(bitsOf(route.y), 0u);
        }
    }
}

// ---- The character of the curve, in the units it is fed ----------------------------------------

TEST(the_release_slows_as_it_dims)
{
    // The plugin's curve, from the resting value toward 0 at 48 kHz. While y is above
    // level, 0.5, the release is an exponential of coefDown a step, about 10 ms: half
    // the depth is gone in 7 ms. Below level the rate blends toward coefScale, a hundred
    // times slower, and the deeper it dims the slower it goes: a tenth of the depth is
    // left at 48 ms, a hundredth at 424, a thousandth at 1.88 s.
    const Vactrol v = tuned(kHostRate);
    const double rest = fromBits(kRestBits);

    struct Landmark {
        double below; // the y the fall has to get under
        double ms;    // about when it does, in milliseconds at the host rate
        double slack; // give or take
    };
    const Landmark kLandmarks[] = {
        {0.9, 1.104, 0.02}, {0.5, 7.250, 0.05}, {0.1, 48.167, 0.2},
        {0.01, 423.667, 1.0}, {1e-3, 1876.8, 3.0}, {1e-4, 4113.5, 8.0},
    };
    constexpr size_t kCount = sizeof kLandmarks / sizeof kLandmarks[0];
    size_t expected[kCount] = {};

    // The double reference says when.
    double y = rest;
    size_t steps = 0;
    for (size_t i = 0; i < kCount; ++i) {
        while (y >= kLandmarks[i].below) {
            y = referenceStep(y, 0.0, v);
            ++steps;
        }
        expected[i] = steps;
        CHECK_NEAR(
            static_cast<double>(steps) * 1e3 / kHostRate, kLandmarks[i].ms, kLandmarks[i].slack
        );
    }
    // Each further 20 dB takes longer than the one before it: 48 ms to -20 dB, 375 more
    // to -40, near eight times as long, and 1,453 more to -60, near four times the
    // second. An exponential of one rate would take the same each time.
    const double kTo20 = static_cast<double>(expected[2]) * 1e3 / kHostRate;
    const double kTo40 = static_cast<double>(expected[3] - expected[2]) * 1e3 / kHostRate;
    const double kTo60 = static_cast<double>(expected[4] - expected[3]) * 1e3 / kHostRate;
    CHECK_NEAR(kTo40 / kTo20, 7.8, 0.2);
    CHECK_NEAR(kTo60 / kTo40, 3.87, 0.1);

    // The float vactrol, through the route's own step, a voice block at a time, is there
    // at the same samples to within a step in 500: the whole of the curve, fast part and
    // slow, is the plugin's and not only where it is fast.
    float zero[kRow];
    fillRow(zero, 0.f);
    Vactrol f = v;
    f.y = rest;
    size_t seen = 0;
    size_t i = 0;
    float previous = fromBits(kRestBits);
    while (i < kCount) {
        const VactrolBlock block = step(f, true, zero);
        for (size_t k = 0; k < kRow && i < kCount; ++k) {
            ++seen;
            const float value = block.samples[k];
            // A fall only.
            CHECK(value < previous);
            previous = value;
            while (i < kCount && static_cast<double>(value) < kLandmarks[i].below) {
                CHECK_NEAR(
                    static_cast<double>(seen), static_cast<double>(expected[i]),
                    static_cast<double>(expected[i]) / 500.0
                );
                ++i;
            }
        }
    }
}

TEST(the_release_never_comes_back_to_exactly_zero)
{
    // The plugin's vactrol has no cut-off. Its release goes on getting slower, and in
    // float it ends where the step no longer moves the value: measured on the plugin,
    // the last sample the release still changes is its 4,398,812th, 91.6 s in, and what
    // it ends at is 3.512494731e-41. It is never exactly zero. The route steps its
    // vactrol just so, and since a route runs while its vactrol is off zero, it runs
    // from its first step on.
    float zero[kRow];
    fillRow(zero, 0.f);
    Vactrol route = tuned(kHostRate);
    route.y = fromBits(kRestBits);
    size_t lastChange = 0;
    float previous = route.y;
    bool neverZero = true;
    constexpr size_t kBlocks = 7'500 * 100; // 100 s
    for (size_t b = 0; b < kBlocks; ++b) {
        const VactrolBlock block = step(route, true, zero);
        for (size_t k = 0; k < kRow; ++k) {
            const float value = block.samples[k];
            if (value != previous) {
                lastChange = b * kRow + k + 1;
            }
            neverZero = neverZero && value > 0.f;
            previous = value;
        }
    }
    CHECK(neverZero);
    CHECK_EQ(lastChange, size_t{4'398'812});
    CHECK_EQ(bitsOf(route.y), kTailBits);
    CHECK_EQ(route.y, 3.512494731e-41f);

    // What that costs: the route goes on writing, block after block. The writes stop
    // mattering long before the value stops moving. The crossfade factor reaches the
    // carrier as fma(r, mod, 1 - r), which is the dry sample again once r times the
    // modulator is under half an ulp of the carrier: measured on the plugin, from the
    // 707,715th sample of the release on, 14.74 s, for a modulator as large as 8.
    Vactrol late = tuned(kHostRate);
    late.y = fromBits(kRestBits);
    const float kMods[] = {-8.f, -4.f, -1.f, -0.5f, 0.5f, 1.f};
    float ones[kBlock];
    fillBlock(ones, 1.f);
    for (size_t b = 0; b <= 11'100; ++b) {
        const VactrolBlock block = step(late, true, zero);
        if (b == 9'999) {
            // 639,936 samples in, 13.3 s: about -160 dB of ring modulation, and the
            // largest modulator here still moves the carrier.
            float carrier[kBlock];
            float mod[kBlock];
            fillBlock(carrier, 1.f);
            fillBlock(mod, -8.f);
            aalto2mod::applyAm(carrier, mod, block.samples + kHalf);
            CHECK(carrier[kBlock - 1] != 1.f);
        }
        if (b == 11'100) {
            // 710,400 samples in, 14.8 s: the write leaves every sample as it was, bit
            // for bit, for the whole block and either half.
            for (float modValue : kMods) {
                float carrier[kBlock];
                float mod[kBlock];
                fillBlock(mod, modValue);
                for (const float* half : {block.samples, block.samples + kHalf}) {
                    fillBlock(carrier, 1.f);
                    aalto2mod::applyAm(carrier, mod, half);
                    CHECK_EQ(firstDifference(carrier, ones, kBlock), kBlock);
                }
            }
        }
    }
}

// ---- The index row of a core call -------------------------------------------------------------

// The host samples of the index row that one core call of an invocation draws on.
constexpr size_t kIndexSamples = static_cast<size_t>(aalto2mod::kHostSamplesPerCoreCall);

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
    std::fill(index, index + kIndexSamples, 0.f);
    CHECK(!aalto2mod::indexRowHasDepth(index));
    // The knob itself.
    std::fill(index, index + kIndexSamples, 5.5f);
    CHECK(aalto2mod::indexRowHasDepth(index));
    // An envelope arriving: one host sample above zero is enough, wherever it is.
    for (size_t at : {size_t{0}, kIndexSamples / 2, kIndexSamples - 1}) {
        std::fill(index, index + kIndexSamples, 0.f);
        index[at] = 1e-3f;
        CHECK(aalto2mod::indexRowHasDepth(index));
    }
    // What gives no depth: below the knob, and a reading that is not a number.
    const float kNaN = std::numeric_limits<float>::quiet_NaN();
    for (float dead : {-1.f, -std::numeric_limits<float>::infinity(), kNaN}) {
        std::fill(index, index + kIndexSamples, dead);
        CHECK(!aalto2mod::indexRowHasDepth(index));
    }
    // A reading that is not a number beside one that is a depth: the depth counts.
    std::fill(index, index + kIndexSamples, kNaN);
    index[kIndexSamples - 1] = 1.f;
    CHECK(aalto2mod::indexRowHasDepth(index));
}

// ---- The AM route -----------------------------------------------------------------------------

TEST(applyAm_leaves_the_carrier_untouched_at_a_zero_factor)
{
    // A route that has never stepped, or one switched on over a row at zero: every
    // vactrol value is exactly 0, and a zero factor writes nothing, not even
    // multiplied by 1, whatever the modulator holds. Either half, and twice over.
    alignas(16) float carrier[kBlock];
    alignas(16) float before[kBlock];
    alignas(16) float mod[kBlock];
    fillAwkward(carrier, mod);
    std::memcpy(before, carrier, sizeof before);
    const VactrolBlock zeros{};
    for (const float* half : {zeros.samples, zeros.samples + kHalf, zeros.samples}) {
        aalto2mod::applyAm(carrier, mod, half);
        CHECK_EQ(firstDifference(carrier, before, kBlock), kBlock);
    }

    // A value that is not a number is no factor either: should a vactrol ever hold
    // one, the route goes dry rather than NaN.
    VactrolBlock nan;
    for (float& sample : nan.samples) {
        sample = std::numeric_limits<float>::quiet_NaN();
    }
    aalto2mod::applyAm(carrier, mod, nan.samples);
    CHECK_EQ(firstDifference(carrier, before, kBlock), kBlock);
}

TEST(applyAm_crossfades_by_the_stepped_row)
{
    // Carrier 0.25, modulator 0.5, the row at the full knob: a route switched on over a
    // held note. The crossfade factor of core sample i is the vactrol's value after the
    // step for host sample i / 2, the depth it stands at, and the carrier goes from dry
    // toward the carrier times the modulator by it.
    const Vactrol v = tuned(kHostRate);
    float row[kRow];
    fillRow(row, kFull);
    constexpr float kDry = 0.25f;
    constexpr float kMod = 0.5f;
    float modulation[kBlock];
    fillBlock(modulation, kMod);

    // The core call that draws on `stepped`, over a fresh carrier: every sample against
    // the formula, never past either end of the crossfade, each vactrol value standing
    // for the two core samples after its host sample, and the crossfade only deepening
    // while the vactrol rises.
    const auto coreCall = [&](float (&carrier)[kBlock], const float* stepped) {
        fillBlock(carrier, kDry);
        aalto2mod::applyAm(carrier, modulation, stepped);
        for (size_t i = 0; i < kBlock; ++i) {
            const double r = stepped[i / 2];
            CHECK_NEAR(carrier[i], kDry * ((1.0 - r) + r * kMod), 1e-7);
            CHECK(carrier[i] <= kDry);
            CHECK(carrier[i] >= kDry * kMod);
            if (i % 2 == 1) {
                CHECK_EQ(carrier[i], carrier[i - 1]);
            }
            if (i > 0) {
                CHECK(carrier[i] <= carrier[i - 1]);
            }
        }
    };

    Vactrol route = v;
    VactrolBlock block = step(route, true, row);
    float first[kBlock];
    float second[kBlock];
    coreCall(first, block.samples);
    coreCall(second, block.samples + kHalf);

    // The very first sample, where the plugin's vactrol was after one step toward the
    // full depth: 0.104528464. A slide, not the jump to 0.125 that a switch would make,
    // and the second core call goes on from where the first left off.
    CHECK_EQ(block.samples[0], 0.104528464f);
    CHECK_NEAR(first[0], kDry * ((1.0 - 0.104528464) + 0.104528464 * kMod), 2e-7);
    CHECK(first[0] > 0.2f);
    CHECK(first[kBlock - 1] < first[0]);
    CHECK(second[0] < first[kBlock - 1]);

    // The vactrol comes to rest three blocks in, a hair short of the full depth; from
    // then on every block is the modulated carrier, 0.25 * 0.5, to within that hair.
    for (size_t b = 1; b < 4; ++b) {
        block = step(route, true, row);
    }
    CHECK_EQ(bitsOf(route.y), kRestBits);
    coreCall(first, block.samples);
    coreCall(second, block.samples + kHalf);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(first[i], kDry * kMod, 1e-6);
        CHECK_NEAR(second[i], kDry * kMod, 1e-6);
    }

    // The depth is where the crossfade stops: at half the knob it ends halfway between
    // the carrier and the modulated carrier, 0.25 * (0.5 + 0.5 * 0.5).
    Vactrol half = v;
    fillRow(row, kFull / 2);
    for (size_t b = 0; b < 8; ++b) {
        block = step(half, true, row);
    }
    coreCall(first, block.samples);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(first[i], kDry * 0.75f, 1e-6);
    }
}

TEST(applyAm_reads_the_half_of_the_block_it_is_handed)
{
    // A voice block whose row stands at the full knob for its first 32 host samples and
    // at zero after: an envelope dropping out in the middle of a block. Carrier 1,
    // modulator 0, so the crossfade takes the carrier down to 1 - r.
    float row[kRow];
    fillRow(row, 0.f);
    for (size_t i = 0; i < kHalf; ++i) {
        row[i] = kFull;
    }
    Vactrol route = tuned(kHostRate);
    const VactrolBlock block = step(route, true, row);
    float silence[kBlock];
    fillBlock(silence, 0.f);

    // The first core call draws on the first half, over which the vactrol rises ...
    float first[kBlock];
    fillBlock(first, 1.f);
    aalto2mod::applyAm(first, silence, block.samples);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(first[i], 1.0 - block.samples[i / 2], 1e-7);
    }
    CHECK(first[kBlock - 1] < first[0]);
    // ... and the second on the second half, over which the vactrol falls back from its
    // first sample, one release step below where the first half left it.
    CHECK_EQ(block.samples[kHalf - 1], 0.970781505f);
    CHECK(block.samples[kHalf] < block.samples[kHalf - 1]);
    float second[kBlock];
    fillBlock(second, 1.f);
    aalto2mod::applyAm(second, silence, block.samples + kHalf);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(second[i], 1.0 - block.samples[kHalf + i / 2], 1e-7);
    }
    CHECK(second[0] > first[kBlock - 1]);
    for (size_t i = 1; i < kBlock; ++i) {
        CHECK(second[i] >= second[i - 1]);
    }
}

TEST(applyAm_takes_the_row_no_deeper_than_the_full_knob)
{
    // A cord can drive the row past the knob's end, to 15 or 20. The depth it gives is
    // held at the full knob, as it always was: the vactrol is fed 1 from the full knob
    // on, so rows at 11, at 15 and at 20 step it alike, block for block, and crossfade
    // exactly alike. (The full depth itself comes to rest a hair short of 1, and leaves
    // that hair of the carrier, 2.4e-7 of it: the rise above.)
    float full[kRow];
    float past[kRow];
    float further[kRow];
    fillRow(full, kFull);
    fillRow(past, 15.f);
    fillRow(further, 20.f);
    Vactrol atFull = tuned(kHostRate);
    Vactrol atPast = tuned(kHostRate);
    Vactrol atFurther = tuned(kHostRate);
    VactrolBlock a;
    VactrolBlock b;
    VactrolBlock c;
    for (size_t i = 0; i < 4; ++i) {
        a = step(atFull, true, full);
        b = step(atPast, true, past);
        c = step(atFurther, true, further);
        CHECK_EQ(std::memcmp(&a, &b, sizeof a), 0);
        CHECK_EQ(std::memcmp(&a, &c, sizeof a), 0);
    }
    CHECK_EQ(bitsOf(atFull.y), kRestBits);
    CHECK_EQ(bitsOf(atPast.y), kRestBits);
    CHECK_EQ(bitsOf(atFurther.y), kRestBits);

    // A modulator that differs from sample to sample, so that a difference in the factor
    // would show in the samples.
    float mod[kBlock];
    for (size_t i = 0; i < kBlock; ++i) {
        mod[i] = static_cast<float>((i * 7) % 13) / 6.f - 1.f;
    }
    float fromFull[kBlock];
    float fromPast[kBlock];
    float fromFurther[kBlock];
    fillBlock(fromFull, 0.3f);
    fillBlock(fromPast, 0.3f);
    fillBlock(fromFurther, 0.3f);
    aalto2mod::applyAm(fromFull, mod, a.samples + kHalf);
    aalto2mod::applyAm(fromPast, mod, b.samples + kHalf);
    aalto2mod::applyAm(fromFurther, mod, c.samples + kHalf);
    CHECK_EQ(std::memcmp(&fromFull, &fromPast, sizeof fromFull), 0);
    CHECK_EQ(std::memcmp(&fromFull, &fromFurther, sizeof fromFull), 0);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(fromFull[i], 0.3f * mod[i], 2e-7);
    }
}

TEST(applyAm_release_is_the_plugins_release)
{
    // A held note, carrier 1 and modulator -1, so the ring-modulated carrier is 1 - 2r.
    // The route settles on the full depth, the toggle goes off, and from then on the
    // vactrol is fed zeros. What is left of the modulation at the end of a block, over a
    // modulator of -1, against what the plugin's own vactrol stood at: 47 per cent 8 ms
    // after the switch, 18 per cent after 25 ms, 8.8 per cent after 55 ms (-21 dB), 3.6
    // per cent after 135 ms and 0.9 per cent after 449 ms (-41 dB). These are the
    // plugin's own numbers for its vactrol on a depth of 0…1.
    struct After {
        size_t block;
        float vactrol;
        double db;
    };
    const After kAfter[] = {
        {5, 0.465695918f, -6.6},
        {18, 0.181805432f, -14.8},
        {40, 0.0884985626f, -21.1},
        {100, 0.0357593447f, -28.9},
        {336, 0.00930956285f, -40.6},
    };
    constexpr size_t kAfterCount = sizeof kAfter / sizeof kAfter[0];
    float row[kRow];
    fillRow(row, kFull); // the row still stands at the full knob
    float modulation[kBlock];
    fillBlock(modulation, -1.f);
    Vactrol route = tuned(kHostRate);
    for (size_t b = 0; b < 4; ++b) {
        step(route, true, row);
    }
    size_t next = 0;
    for (size_t b = 0; next < kAfterCount; ++b) {
        const VactrolBlock block = step(route, false, row);
        if (b != kAfter[next].block) {
            continue;
        }
        CHECK_EQ(route.y, kAfter[next].vactrol);
        float carrier[kBlock];
        fillBlock(carrier, 1.f);
        aalto2mod::applyAm(carrier, modulation, block.samples + kHalf);
        const double r = kAfter[next].vactrol;
        CHECK_NEAR(carrier[kBlock - 1], 1.0 - 2.0 * r, 1e-7);
        CHECK_NEAR(20.0 * std::log10(r), kAfter[next].db, 0.1);
        ++next;
    }
}

// ---- The timbre route ------------------------------------------------------------------------

TEST(applyTimbreMod_leaves_the_buffer_untouched_at_a_zero_factor)
{
    // A route that has never stepped, or one switched on over a row at zero: a zero
    // factor writes nothing. The buffer holds what a write would change even by adding
    // nothing: a negative zero, values outside the knob's range, infinities and a NaN,
    // all of which the clamp maps elsewhere. The modulator holds infinities and NaNs.
    alignas(16) float timbre[kBlock];
    alignas(16) float before[kBlock];
    alignas(16) float mod[kBlock];
    fillAwkward(timbre, mod);
    std::memcpy(before, timbre, sizeof before);
    const VactrolBlock zeros{};
    for (const float* half : {zeros.samples, zeros.samples + kHalf, zeros.samples}) {
        aalto2mod::applyTimbreMod(timbre, mod, half);
        CHECK_EQ(firstDifference(timbre, before, kBlock), kBlock);
    }

    // A value that is not a number is no factor either.
    VactrolBlock nan;
    for (float& sample : nan.samples) {
        sample = std::numeric_limits<float>::quiet_NaN();
    }
    aalto2mod::applyTimbreMod(timbre, mod, nan.samples);
    CHECK_EQ(firstDifference(timbre, before, kBlock), kBlock);
}

TEST(applyTimbreMod_sweeps_by_the_stepped_row)
{
    // The timbre knob in the middle of its range and a modulator of +1 or -1: at the
    // full knob the modulator swings the fold amount by the knob's whole range to either
    // side of where the knob stands, t + r * mod, clamped at the ends of the range. At
    // half the knob it settles on the ends, at a quarter of it a quarter of the range
    // from the knob. Every core call works on a fresh buffer, as the resampler draws one
    // before each call; only the vactrol carries over.
    float row[kRow];
    float mod[kBlock];
    float buffer[kBlock];

    // Runs `blocks` voice blocks of the route at the reading `reading`, with the
    // modulator `modValue`, and checks the first block's first core call and the last
    // block's second core call against the formula; returns the factor the last block
    // stands at.
    const auto sweep = [&](float modValue, float reading, size_t blocks) {
        Vactrol route = tuned(kHostRate);
        fillRow(row, reading);
        fillBlock(mod, modValue);
        // The sweep runs up from the knob for a positive modulator and down for a
        // negative one.
        const bool up = modValue > 0.f;
        VactrolBlock block{};
        for (size_t b = 0; b < blocks; ++b) {
            block = step(route, true, row);
            if (b == 0) {
                fillBlock(buffer, 0.5f);
                aalto2mod::applyTimbreMod(buffer, mod, block.samples);
                for (size_t i = 0; i < kBlock; ++i) {
                    CHECK(std::isfinite(buffer[i]));
                    CHECK(buffer[i] >= 0.f);
                    CHECK(buffer[i] <= 1.f);
                    CHECK(up ? buffer[i] >= 0.5f : buffer[i] <= 0.5f);
                    CHECK_NEAR(
                        buffer[i],
                        referenceTimbre(0.5, modValue, block.samples[i / 2]),
                        1e-6
                    );
                    if (i % 2 == 1) {
                        CHECK_EQ(buffer[i], buffer[i - 1]);
                    }
                    if (i > 0) {
                        CHECK(up ? buffer[i] >= buffer[i - 1] : buffer[i] <= buffer[i - 1]);
                    }
                }
            }
        }
        fillBlock(buffer, 0.5f);
        aalto2mod::applyTimbreMod(buffer, mod, block.samples + kHalf);
        for (size_t i = 0; i < kBlock; ++i) {
            CHECK(std::isfinite(buffer[i]));
            CHECK(buffer[i] >= 0.f);
            CHECK(buffer[i] <= 1.f);
            CHECK_NEAR(
                buffer[i],
                referenceTimbre(0.5, modValue, block.samples[kHalf + i / 2]),
                1e-6
            );
        }
        return route.y;
    };

    // The full knob: the sweep ends clamped at the top of the range, and at the bottom.
    CHECK_NEAR(sweep(1.f, kFull, 8), 1.0, 1e-6);
    CHECK_NEAR(sweep(-1.f, kFull, 8), 1.0, 1e-6);
    // Half the knob: a swing of half the range, which from the middle ends just inside
    // the ends of the range.
    CHECK_NEAR(sweep(1.f, kFull / 2, 8), 0.5, 1e-5);
    CHECK_NEAR(sweep(-1.f, kFull / 2, 8), 0.5, 1e-5);
    // A quarter of it.
    CHECK_NEAR(sweep(1.f, kFull / 4, 8), 0.25, 1e-5);
    CHECK_NEAR(sweep(-1.f, kFull / 4, 8), 0.25, 1e-5);
}

TEST(applyTimbreMod_reads_the_half_of_the_block_it_is_handed)
{
    // A voice block whose row stands at the full knob for its first 32 host samples and
    // at zero after. Timbre 0, modulator +1: the fold amount is r itself, rising over
    // the first core call and falling back over the second.
    float row[kRow];
    fillRow(row, 0.f);
    for (size_t i = 0; i < kHalf; ++i) {
        row[i] = kFull;
    }
    Vactrol route = tuned(kHostRate);
    const VactrolBlock block = step(route, true, row);
    float mod[kBlock];
    fillBlock(mod, 1.f);

    float first[kBlock];
    fillBlock(first, 0.f);
    aalto2mod::applyTimbreMod(first, mod, block.samples);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(first[i], block.samples[i / 2], 1e-7);
    }
    float second[kBlock];
    fillBlock(second, 0.f);
    aalto2mod::applyTimbreMod(second, mod, block.samples + kHalf);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(second[i], block.samples[kHalf + i / 2], 1e-7);
    }
    // The second half turns back at its first sample.
    CHECK(second[0] < first[kBlock - 1]);
    for (size_t i = 1; i < kBlock; ++i) {
        CHECK(second[i] <= second[i - 1]);
    }
}

TEST(applyTimbreMod_takes_the_row_no_deeper_than_the_full_knob)
{
    // As for the AM route: rows driven to 15 and to 20 give the depth of the full knob,
    // the vactrol being fed 1 from the full knob on. The three vactrols step alike, block
    // for block, the buffers come out the same, bit for bit, and each is the clamp of the
    // knob's position plus the modulator, to within the hair the full depth rests short
    // of 1.
    float full[kRow];
    float past[kRow];
    float further[kRow];
    fillRow(full, kFull);
    fillRow(past, 15.f);
    fillRow(further, 20.f);
    Vactrol atFull = tuned(kHostRate);
    Vactrol atPast = tuned(kHostRate);
    Vactrol atFurther = tuned(kHostRate);
    VactrolBlock a;
    VactrolBlock b;
    VactrolBlock c;
    for (size_t i = 0; i < 4; ++i) {
        a = step(atFull, true, full);
        b = step(atPast, true, past);
        c = step(atFurther, true, further);
        CHECK_EQ(std::memcmp(&a, &b, sizeof a), 0);
        CHECK_EQ(std::memcmp(&a, &c, sizeof a), 0);
    }
    float mod[kBlock];
    for (size_t i = 0; i < kBlock; ++i) {
        mod[i] = static_cast<float>((i * 7) % 13) / 6.f - 1.f;
    }
    float fromFull[kBlock];
    float fromPast[kBlock];
    float fromFurther[kBlock];
    fillBlock(fromFull, 0.5f);
    fillBlock(fromPast, 0.5f);
    fillBlock(fromFurther, 0.5f);
    aalto2mod::applyTimbreMod(fromFull, mod, a.samples);
    aalto2mod::applyTimbreMod(fromPast, mod, b.samples);
    aalto2mod::applyTimbreMod(fromFurther, mod, c.samples);
    CHECK_EQ(std::memcmp(&fromFull, &fromPast, sizeof fromFull), 0);
    CHECK_EQ(std::memcmp(&fromFull, &fromFurther, sizeof fromFull), 0);
    for (size_t i = 0; i < kBlock; ++i) {
        CHECK_NEAR(fromFull[i], referenceTimbre(0.5, mod[i], 1.0), 2e-7);
    }
}

TEST(applyTimbreMod_is_finite_at_extremes)
{
    // The knob at its minimum (0) and a hair above it, and arguments the knob cannot
    // give (5 and -1); a modulator at either end of its range, a NaN and both
    // infinities; the full knob.
    const float kInf = std::numeric_limits<float>::infinity();
    const float kNaN = std::numeric_limits<float>::quiet_NaN();
    float row[kRow];
    fillRow(row, kFull);
    for (float t : {0.f, 1e-30f, 5.f, -1.f}) {
        for (float modValue : {-1.f, 1.f, kNaN, kInf, -kInf}) {
            Vactrol route = tuned(kHostRate);
            float mod[kBlock];
            fillBlock(mod, modValue);

            // The first block, where the crossfade factor rises from its first step to
            // about 97 per cent: every sample finite, inside the knob's range, and what
            // the formula makes of the two inputs.
            VactrolBlock block = step(route, true, row);
            float first[kBlock];
            fillBlock(first, t);
            aalto2mod::applyTimbreMod(first, mod, block.samples);
            for (size_t i = 0; i < kBlock; ++i) {
                CHECK(std::isfinite(first[i]));
                CHECK(first[i] >= 0.f);
                CHECK(first[i] <= 1.f);
                CHECK_NEAR(
                    first[i], referenceTimbre(t, modValue, block.samples[i / 2]),
                    1e-6
                );
            }

            // A settled block, the swing at its full size: the same.
            for (size_t b = 1; b < 8; ++b) {
                block = step(route, true, row);
            }
            float last[kBlock];
            fillBlock(last, t);
            aalto2mod::applyTimbreMod(last, mod, block.samples + kHalf);
            for (size_t i = 0; i < kBlock; ++i) {
                CHECK(std::isfinite(last[i]));
                CHECK(last[i] >= 0.f);
                CHECK(last[i] <= 1.f);
                CHECK_NEAR(
                    last[i],
                    referenceTimbre(t, modValue, block.samples[kHalf + i / 2]),
                    1e-6
                );
            }
        }
    }
}

TEST(applyTimbreMod_turns_a_nan_result_into_zero)
{
    // The rule behind the NaN cases, on its own: a NaN result becomes exactly 0, where
    // std::clamp would hand the NaN on to the waveshaper. A NaN modulator does it, and
    // so does a NaN already in the buffer.
    float row[kRow];
    fillRow(row, kFull);
    Vactrol route = tuned(kHostRate);
    const VactrolBlock block = step(route, true, row);
    float mod[kBlock];
    fillBlock(mod, std::numeric_limits<float>::quiet_NaN());
    float timbre[kBlock];
    fillBlock(timbre, 0.5f);
    aalto2mod::applyTimbreMod(timbre, mod, block.samples);
    static const float kZeros[kBlock] = {};
    CHECK_EQ(firstDifference(timbre, kZeros, kBlock), kBlock);

    fillBlock(mod, 1.f);
    for (float& sample : timbre) {
        sample = std::numeric_limits<float>::quiet_NaN();
    }
    aalto2mod::applyTimbreMod(timbre, mod, block.samples);
    CHECK_EQ(firstDifference(timbre, kZeros, kBlock), kBlock);
}
