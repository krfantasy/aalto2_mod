#include "osc_state.hpp"

#include "probe.hpp"

// The hook bodies of the timbre and the AM route: the after-core hook and the
// core-timbre hook, which work on the buffers of one AaltoOscillator::processCore call,
// and the timbre-meter hook, which hands the timbre route's modulation display to the
// plugin. The extern "C" aliases at the end of the file are what the three stubs in
// hooks_arm64.S call.
//
// All three hooks find their oscillator's entry with lookupState, and never claim one.
// The voice hook of the same oscillator invocation claimed or refreshed the entry a
// moment before, tuned its vactrols for the plugin's sample rate, and it is the only
// hook that writes the table or reads the clock. An
// oscillator without an entry, which only the all-fresh overflow of the table can
// bring about (osc_state.hpp), makes a hook return at once: nothing is written to its
// buffer or to its voice.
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
// times the modulator, as deep as the mod index knob stands (applyAm in dsp.cpp). The
// crossfade factor is the y of the oscillator's own vactrol, the plugin's ml::Vactrol
// that smooths its oscillator's mod signals, stepped once per core sample: it rises in
// a fraction of a millisecond and falls with the plugin vactrol's release, and every
// oscillator of every instance fades on its own.
//
// With AM off, the default, and no crossfade left to fade out, nothing is written:
// the call finds the entry, reads its three values and returns.
//
// The core-timbre hook body. aalto2mod_stub_core_timbre calls it inside processCore,
// after the loop that made this half-block's modulator and before the code that
// consumes the timbre: with the timbre buffer the core is about to read (the knob's
// position itself, 64 samples the oscillator's resampler drew for this call), the
// modulator that loop has just written, and the oscillator itself: x21 at the site.
//
// With the oscillator's timbre toggle on, the modulator is added to that buffer in
// place, around the knob's position and as deep as the mod index knob stands
// (applyTimbreMod in dsp.cpp), so the carrier's fold amount moves with the modulator.
// The sweep's factor lives in the oscillator's own vactrol, like the AM crossfade, and
// every oscillator sweeps on its own. The core
// reads the buffer only after the site, and the resampler draws it anew for every
// call, so the edit reaches the core and nothing else.
//
// Each call also folds its block, as it stands then, into the entry's timbre meter:
// the display of the timbre route is drawn from what the core was handed, not from the
// knob's row.
//
// With timbre off, the default, and no sweep left to fade out, nothing is written:
// the core consumes the buffer exactly as the resampler drew it.
//
// The timbre-meter hook body. aalto2mod_stub_timbre_meter calls it at the end of the
// oscillator stage of AaltoSynth::processVoice, once the plugin's own modulation meter
// has stored the timbre knob's pair: with the oscillator (x19 + 0x160) and x19, the
// voice at + kVoiceX19Offset. When the route measured a pair in this invocation, it is
// stored over the plugin's, so the timbre dial shows the route's swing where the pitch
// dial shows the FM's. Nothing else of the display is the mod's: the plugin publishes
// the pair and the dial draws it, as for every knob. When no pair is waiting, with the
// route off, the pair the plugin stored stays.
//
// Audio thread: no allocation, no lock, no log, no throw.

extern "C" void aalto2mod_after_core(
    float* carrier, const float* in7, const float* mod, const void* frameSp, const void* osc
);
extern "C" void aalto2mod_core_timbre(float* timbreArg, const float* mod, const void* osc);
extern "C" void aalto2mod_timbre_meter(const void* osc, void* voiceX19);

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

} // namespace

void afterCore(
    float* carrier, const float* in7, const float* mod, const void* frameSp, const void* osc,
    const ml::Api& api
)
{
    (void)in7; // the dump reads the sibling rows from frameSp's fixed offsets
    OscState* const st = lookupState(osc);
    if (st == nullptr) {
        return;
    }
    if (probe::enabled()) {
        probe::dumpCore(frameSp, carrier, mod, st->index);
    }

    const bool enabled = st->am >= 0.5f;
    const float depth = depthFromIndex(st->index);
    // The route runs while it is on with a depth to modulate at, and for as long as its
    // crossfade is still fading back to dry: after the toggle went off, or the knob came
    // down to zero. Any other time it would leave the carrier as it is, so it does.
    const bool running = (enabled && depth > 0.f) || st->amVactrol.y != 0.f;
    if (!running) {
        return;
    }
    applyAm(carrier, mod, depth, enabled ? 1.f : 0.f, st->amVactrol, api.vactrolProcess);
}

void timbreMod(float* timbreArg, const float* mod, const void* osc, const ml::Api& api)
{
    OscState* const st = lookupState(osc);
    if (st == nullptr) {
        return;
    }
    const bool enabled = st->timbreMod >= 0.5f;
    const float depth = depthFromIndex(st->index);
    // The route runs while it is on with a depth to modulate at, and for as long as its
    // sweep is still fading back to the knob: after the toggle went off, or the knob came
    // down to zero. Any other time it would leave the timbre as it is, so it does.
    const bool running = (enabled && depth > 0.f) || st->tmVactrol.y != 0.f;
    if (!running) {
        return;
    }
    applyTimbreMod(timbreArg, mod, depth, enabled ? 1.f : 0.f, st->tmVactrol, api.vactrolProcess);
    // The core is about to read this buffer. What it holds now is the fold amount as the
    // route modulated it, and that is what the timbre dial is shown.
    foldTimbreMeter(*st, timbreArg);
}

void timbreMeter(const void* osc, void* voiceX19)
{
    OscState* const st = lookupState(osc);
    if (st == nullptr || !st->tmMeterValid) {
        return;
    }
    // The pair is this invocation's alone. It is spent here, stored or not, so that none
    // of it can show in the next invocation.
    st->tmMeterValid = false;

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
    *reinterpret_cast<float*>(x19 + b203::kVoiceMeterTimbreLeastFromX19) = st->tmMeterMin;
    *reinterpret_cast<float*>(x19 + b203::kVoiceMeterTimbreGreatestFromX19) = st->tmMeterMax;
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
