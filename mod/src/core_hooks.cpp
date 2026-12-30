#include "osc_state.hpp"

#include "probe.hpp"

// The hook bodies of the timbre and the AM route: the after-core hook and the
// core-timbre hook, which work on the buffers of one AaltoOscillator::processCore call,
// the timbre-meter hook, which hands the timbre route's modulation display to the
// plugin, and the AM-meter hook, which hands the AM route's amplitude swing to the
// carrier's amplitude dial in the publisher. The extern "C" aliases at the end of the
// file are what the four stubs in hooks_arm64.S call.
//
// All four hooks pin their oscillator's entry with lookupPinnedState and never claim
// one. The voice hook of the same oscillator invocation claimed or refreshed the entry
// a moment before, tuned its vactrols for the plugin's sample rate, kept in it the
// index row of the block as the plugin laid it out, and pinned the entry for the whole
// invocation (OscState::voiceLease). Each hook takes its own pin for as long as it
// touches the entry, so reclamation cannot reach it even while a hook runs. The
// timbre-meter hook is the terminal hook: it releases the invocation's pin. The AM-meter
// hook runs after the voices, in processBlock's publisher, and pins each oscillator's
// entry only long enough to read and consume its AM meter pair.
//
// An oscillator without an entry makes a hook return at once: nothing is written to its
// buffer or to its voice. That happens only when the voice hook could not acquire a slot
// because all 256 entries were pinned by other invocations (osc_state.hpp).
//
// The depth of both routes is the mod index as the patch leaves it: the entry's index
// row, the knob and whatever is patched into the knob, in the real units the oscillator
// is given. A route's vactrol is run over that row, all 64 host samples of it, once per
// oscillator invocation — at the first core call of the invocation in which the route
// runs — through the plugin's block form, the step the oscillator's own operator()
// takes on the same row for its FM depth (nextRouteHalf below). What it is fed is the
// row read as the route's mod depth, the index over the full knob, 0…1 (depthFromIndex
// in dsp.cpp): the depth the routes have always taken from the knob, half the knob
// being half depth and nothing beyond the full knob sweeping further. The 0…11 of the
// index is the FM's scale, and is the oscillator's own vactrol's to work in. So an
// envelope or an LFO patched into the mod index drives the routes as it drives the FM,
// with the knob itself at zero or anywhere else, and the depth of a crossfade is the
// route's vactrol's value.
//
// The after-core hook body. aalto2mod_stub_after_core calls it after each processCore
// call of AaltoOscillator::operator() returns — two per oscillator invocation — with
// the carrier buffer the core wrote, the in7 row (the anchor of the frame layout), the
// modulator buffer, the frame's sp and the oscillator itself: x22 at the site, the
// same pointer the voice hook refreshed the entry with. The stub hands the hook the
// plugin-call table too: the route's vactrol steps through it.
//
// Two things happen here, in this order. The probe dump, when the probe is on: first,
// so that it shows the carrier as the core wrote it. Then the AM route: with the
// oscillator's AM toggle on, the carrier is crossfaded in place toward the carrier
// times the modulator (applyAm in dsp.cpp). The crossfade factor is the route's own
// vactrol, the plugin's ml::Vactrol that smooths the oscillator's mod signals: it rises
// in a fraction of a millisecond and falls with the plugin vactrol's release, and
// every oscillator of every instance fades on its own.
//
// With AM off, the default, and the vactrol at zero, nothing is written: the call pins
// the entry, reads its values and returns. From its first step on, a vactrol
// never comes back to exactly zero (dsp.hpp), so its route keeps running; what it then
// writes changes nothing, sample for sample, the crossfade factor being too small to
// reach the sample.
//
// The core-timbre hook body. aalto2mod_stub_core_timbre calls it inside processCore,
// after the loop that made this half-block's modulator and before the code that
// consumes the timbre: with the timbre buffer the core is about to read (the knob's
// position itself, 64 samples the oscillator's resampler drew for this call), the
// modulator that loop has just written, and the oscillator itself: x21 at the site.
//
// With the oscillator's timbre toggle on, the modulator is added to that buffer in
// place, around the knob's position and as deep as the route's vactrol stands at each
// sample (applyTimbreMod in dsp.cpp), so the carrier's fold amount moves with the
// modulator. The sweep's factor lives in the oscillator's own vactrol, like the AM
// crossfade, and every oscillator sweeps on its own. The core reads the buffer only
// after the site, and the resampler draws it anew for every call, so the edit reaches
// the core and nothing else.
//
// Each call also folds its block, as it stands then, into the entry's timbre meter:
// the display of the timbre route is drawn from what the core was handed, not from the
// knob's row. What the route swept follows the index row, so an envelope patched into
// the mod index moves the dial as it moves the pitch dial under FM.
//
// With timbre off, the default, and the vactrol at zero, nothing is written: the core
// consumes the buffer exactly as the resampler drew it.
//
// The timbre-meter hook body. aalto2mod_stub_timbre_meter calls it at the end of the
// oscillator stage of AaltoSynth::processVoice, once the plugin's own modulation meter
// has stored the timbre knob's pair: with the oscillator (x19 + 0x160) and x19, the
// voice at + kVoiceX19Offset. It runs once per oscillator invocation, whatever the
// editor is showing, and is the invocation's terminal hook: it releases the lease the
// voice hook held across the oscillator call, then keeps its own pin until it returns.
// When the route measured a pair in this invocation, it is
// stored over the plugin's, so the timbre dial shows the route's swing where the pitch
// dial shows the FM's. Nothing else of the display is the mod's: the plugin publishes
// the pair and the dial draws it, as for every knob. When no pair is waiting, with the
// route off, the pair the plugin stored stays.
//
// The AM-meter hook body. aalto2mod_stub_am_meter calls it in AaltoSynth::processBlock's
// publisher, at 0x2017c, for every table entry whose meter draws one voice: after the
// publisher has computed that entry's pair from its smoothed parameter signal into the
// frame at sp + 0x5c0, and before the editor check and publication. Only the carrier's
// output level, entry 68, is the AM route's: for it the hook gathers the pair each of
// the synthesizer's voices folded in afterCore, spends every one, and replaces the stock
// carrier-out pair with the carrier amplitude range the AM route left: the level the
// publisher found times the gain magnitude range, clamped to the dial's 0…1. For every
// other entry it returns without touching anything; with no AM pair waiting the stock
// pair stays. The dial is the plugin's own: the publisher and Dial::draw take the pair
// from here.
//
// Audio thread: no allocation, no lock, no log, no throw.

#include <cmath>

extern "C" void aalto2mod_after_core(
    float* carrier, const float* in7, const float* mod, const void* frameSp, const void* osc
);
extern "C" void aalto2mod_core_timbre(float* timbreArg, const float* mod, const void* osc);
extern "C" void aalto2mod_timbre_meter(const void* osc, void* voiceX19);
extern "C" void aalto2mod_am_meter(const void* synth, int index, float* pair);

namespace aalto2mod {

namespace {

// Folds one core call's timbre block into the entry's timbre meter: from here on the
// meter is the least and the greatest sample the route has left in this oscillator
// invocation so far. A first block is the meter, a later one can only widen it. Every
// sample of a block the route wrote is finite, 0…1: applyTimbreMod's clamp saw to each.
void foldTimbreMeter(OscState& st, const float* timbre)
{
    float least = timbre[0];
    float greatest = timbre[0];
    for (int i = 1; i < kCoreBlockSamples; ++i) {
        if (timbre[i] < least) {
            least = timbre[i];
        }
        if (timbre[i] > greatest) {
            greatest = timbre[i];
        }
    }
    if (st.tmMeterValid) {
        if (st.tmMeterMin < least) {
            least = st.tmMeterMin;
        }
        if (st.tmMeterMax > greatest) {
            greatest = st.tmMeterMax;
        }
    }
    st.tmMeterMin = least;
    st.tmMeterMax = greatest;
    st.tmMeterValid = true;
}

// Folds one core call's AM gain block into the entry's AM meter: the least and the
// greatest magnitude of the amplitude factor the route applied, 0…1. `r` and `mod[i]`
// are read as applyAm reads them, so a sample the route leaves dry (r not above 0)
// counts as the dry amplitude, factor 1, and a sample the route multiplies by a
// negative factor counts at its magnitude. A factor that is not a number is measured as
// 0, and one above 1 is held at 1, so the pair stays finite and inside the dial's range.
void foldAmMeter(OscState& st, const float* mod, const float* stepped)
{
    float least = 1.f;
    float greatest = 0.f;
    for (int i = 0; i < kCoreBlockSamples; ++i) {
        const float r = stepped[i / kCoreCallsPerVoiceBlock];
        float gain = 1.f;
        if (r > 0.f) {
            gain = std::fabs((1.f - r) + r * mod[i]);
            if (!(gain > 0.f)) {
                gain = 0.f; // zero, or not a number
            }
            else if (gain > 1.f) {
                gain = 1.f;
            }
        }
        if (gain < least) {
            least = gain;
        }
        if (gain > greatest) {
            greatest = gain;
        }
    }
    if (st.amMeterValid) {
        if (st.amMeterMin < least) {
            least = st.amMeterMin;
        }
        if (st.amMeterMax > greatest) {
            greatest = st.amMeterMax;
        }
    }
    st.amMeterMin = least;
    st.amMeterMax = greatest;
    st.amMeterValid = true;
}

// Whether a route runs in a core call: while its toggle is on with something in this
// half of the index row to modulate at, and for as long as its vactrol is off zero:
// after the toggle went off, or the row came down to zero. A vactrol never comes back
// to exactly zero (dsp.hpp), so from its first step on its route runs in every core
// call. Any other time a route would leave its buffer as it is, so it does not run.
bool routeRuns(bool enabled, const float* index, float y)
{
    return (enabled && indexRowHasDepth(index)) || y != 0.f;
}

// One route's share of a core call: the kHostSamplesPerCoreCall vactrol values that the
// core call draws on — half of the route's block, the half number `route.call` of the
// invocation, the count moved on to the next — or nullptr when the route does not run
// (routeRuns). Two core calls to an invocation, the first over the first half of the row
// and the second over the second, and the voice hook starts the count over at every
// invocation. A route keeps its own count, since the hooks may be installed one without
// the other.
//
// The vactrol is stepped once per oscillator invocation, over the whole row, at the
// first core call in which the route runs. That it is not stepped in a core call the
// route sits out changes nothing, value for value: the route sits out only while its
// vactrol is exactly zero and this core call's half of the row would not lift it, or
// while its toggle is off; and a vactrol at exactly zero, run toward zeros, stays
// there. The other half of the row is never lost: the second core call draws on it,
// and runs whenever its half would lift the vactrol or the vactrol is off zero already.
const float* nextRouteHalf(
    RouteState& route, bool enabled, const float* indexRow, const ml::Api& api
)
{
    const int half = route.call;
    route.call = static_cast<uint8_t>((route.call + 1) % kCoreCallsPerVoiceBlock);
    const float* const index = indexRow + half * kHostSamplesPerCoreCall;
    if (!routeRuns(enabled, index, route.vactrol.y)) {
        return nullptr;
    }
    if (!route.stepped) {
        stepRouteVactrol(route.vactrol, enabled, indexRow, route.block, api.vactrolProcessBlock);
        route.stepped = true;
    }
    return route.block.samples + half * kHostSamplesPerCoreCall;
}

} // namespace

void afterCore(
    float* carrier, const float* in7, const float* mod, const void* frameSp, const void* osc,
    const ml::Api& api
)
{
    (void)in7; // the dump reads the sibling rows from frameSp's fixed offsets
    StatePin pin = lookupPinnedState(osc);
    if (!pin) {
        return;
    }
    OscState& st = *pin;
    if (probe::enabled()) {
        probe::dumpCore(frameSp, carrier, mod, st.index);
    }

    if (const float* stepped = nextRouteHalf(st.amRoute, st.am >= 0.5f, st.indexRow, api)) {
        applyAm(carrier, mod, stepped);
        // What the route left the carrier's amplitude at, folded for the carrier-out
        // dial's meter.
        foldAmMeter(st, mod, stepped);
    }
}

void timbreMod(float* timbreArg, const float* mod, const void* osc, const ml::Api& api)
{
    StatePin pin = lookupPinnedState(osc);
    if (!pin) {
        return;
    }
    OscState& st = *pin;
    if (const float* stepped =
            nextRouteHalf(st.tmRoute, st.timbreMod >= 0.5f, st.indexRow, api)) {
        applyTimbreMod(timbreArg, mod, stepped);
        // The core is about to read this buffer. What it holds now is the fold amount as
        // the route modulated it, and that is what the timbre dial is shown.
        foldTimbreMeter(st, timbreArg);
    }
}

void timbreMeter(const void* osc, void* voiceX19)
{
    StatePin pin = lookupPinnedState(osc);
    if (!pin) {
        return;
    }
    OscState& st = *pin;
    // The oscillator stage is over: this pin now keeps the entry alive, and the one
    // the voice hook held across the call can go back to the table.
    releaseVoiceLease(st);
    if (!st.tmMeterValid) {
        return;
    }
    // The pair is this invocation's alone. It is spent here, stored or not, so that none
    // of it can show in the next invocation.
    st.tmMeterValid = false;

    // The meter rows are addressed from x19, as the plugin's own store of this pair is.
    // The byte that says whether the plugin's pass ran in this call, as it did for that
    // pair, is addressed from the voice's start, x19 − kVoiceX19Offset.
    auto* const x19 = static_cast<unsigned char*>(voiceX19);
    constexpr uint32_t editorByte = b203::kVoiceEditorVisible - b203::kVoiceX19Offset;
    if ((x19[editorByte] & 1u) == 0) {
        return; // the editor is closed: the plugin left its meters as they were
    }
    static_assert(b203::kVoiceMeterTimbreLeastFromX19 % alignof(float) == 0);
    static_assert(b203::kVoiceMeterTimbreGreatestFromX19 % alignof(float) == 0);
    *reinterpret_cast<float*>(x19 + b203::kVoiceMeterTimbreLeastFromX19) = st.tmMeterMin;
    *reinterpret_cast<float*>(x19 + b203::kVoiceMeterTimbreGreatestFromX19) = st.tmMeterMax;
}

void amMeter(const void* synth, int index, float* pair)
{
    if (index != static_cast<int>(b203::kMeterIndexCarrierOut)) {
        return;
    }
    const auto* const bytes = static_cast<const unsigned char*>(synth);
    bool measured = false;
    float gainMin = 0.f;
    float gainMax = 0.f;
    for (uint32_t v = 0; v < b203::kVoiceCount; ++v) {
        const void* const osc = bytes + static_cast<size_t>(v) * b203::kVoiceStride +
                                b203::kVoiceOscillatorOffset;
        StatePin pin = lookupPinnedState(osc);
        if (!pin) {
            continue;
        }
        OscState& st = *pin;
        if (!st.amMeterValid) {
            continue;
        }
        // A voice's pair belongs to this block alone: spend it now, whether or not the
        // editor is open and whether or not another voice measured one too.
        const float least = st.amMeterMin;
        const float greatest = st.amMeterMax;
        st.amMeterValid = false;
        if (!measured) {
            gainMin = least;
            gainMax = greatest;
            measured = true;
        }
        else {
            if (least < gainMin) {
                gainMin = least;
            }
            if (greatest > gainMax) {
                gainMax = greatest;
            }
        }
    }
    if (!measured) {
        return;
    }
    // The publisher's own pair is the carrier-out level over the block, from its
    // smoothed parameter signal. The carrier's amplitude is that level times the AM
    // factor, so the dial's pair is the product: least with least, greatest with
    // greatest. Both are clamped to the dial's 0…1 range.
    float levelLeast = pair[0];
    float levelGreatest = pair[1];
    if (!(levelLeast >= 0.f)) {
        levelLeast = 0.f;
    }
    else if (levelLeast > 1.f) {
        levelLeast = 1.f;
    }
    if (!(levelGreatest >= 0.f)) {
        levelGreatest = 0.f;
    }
    else if (levelGreatest > 1.f) {
        levelGreatest = 1.f;
    }
    if (levelGreatest < levelLeast) {
        levelGreatest = levelLeast;
    }
    float least = levelLeast * gainMin;
    float greatest = levelGreatest * gainMax;
    if (least > greatest) {
        least = greatest;
    }
    if (!(least >= 0.f)) {
        least = 0.f;
    }
    if (!(greatest >= 0.f)) {
        greatest = 0.f;
    }
    else if (greatest > 1.f) {
        greatest = 1.f;
    }
    if (least > greatest) {
        least = greatest;
    }
    pair[0] = least;
    pair[1] = greatest;
}

} // namespace aalto2mod

extern "C" void aalto2mod_after_core(
    float* carrier, const float* in7, const float* mod, const void* frameSp, const void* osc
)
{
    aalto2mod::afterCore(carrier, in7, mod, frameSp, osc, aalto2mod::ml::pluginApi());
}

extern "C" void aalto2mod_core_timbre(float* timbreArg, const float* mod, const void* osc)
{
    aalto2mod::timbreMod(timbreArg, mod, osc, aalto2mod::ml::pluginApi());
}

extern "C" void aalto2mod_timbre_meter(const void* osc, void* voiceX19)
{
    aalto2mod::timbreMeter(osc, voiceX19);
}

extern "C" void aalto2mod_am_meter(const void* synth, int index, float* pair)
{
    aalto2mod::amMeter(synth, index, pair);
}
