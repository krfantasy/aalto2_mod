#include "osc_state.hpp"

#include "probe.hpp"

// The voice hook body. aalto2mod_stub_voice calls the extern "C" alias below, just
// before the plugin's own call of AaltoOscillator::operator() in processVoice, with
// the oscillator (`x19 + 0x160`, which is voice + 0x4b0), the synthesizer and the
// 8-row input buffer of the block. It returns the block the oscillator is to be called
// with, and the stub hands that to the call in place of the plugin's own.
//
// Audio thread: no allocation, no lock, no log, no throw, and nothing initialised
// here on the first call — the table is zero-initialised static storage claimed or
// pinned by compare-exchanges on its lease, its stale window was set by the load
// constructor, the parameter paths are compile-time constants and the plugin-call
// table was warmed by the load constructor. The one clock read of the audio path is
// made here, once per call, in acquireVoiceState: mach_absolute_time(), a counter
// register read in user space on this machine.
//
// The vactrols of a new entry are the one thing computed on a first call: their
// rates, by the plugin's own calcCoeffs from the rate the plugin tuned the
// oscillator's vactrols for (tuneVactrols in osc_state.cpp). Three sinf calls each,
// once per rate; the calls after find the entry tuned and do nothing.
//
// Four voices pass here per 64-frame host block, from any number of plugin
// instances on parallel threads. Every value lives in the oscillator's own entry,
// and this hook keeps the entry's pin for the whole invocation: it is the
// invocation's lease until the timbre-meter hook at the end of the oscillator stage
// releases it (releaseVoiceLease). While pinned, no other thread can claim or reset
// the entry, so the gated block returned below stays the oscillator's alone until
// the plugin has copied it, and the hooks during and after the core still find the
// entry. If all 256 entries are pinned at once — more than 256 invocations in flight
// together — acquireVoiceState returns nullptr and this call runs dry with the
// plugin's own block: no gating, no routes.
//
// The routes' depth is the mod index as the patch leaves it. The AM and the timbre
// route read it from the entry's index row, which is kept here from the plugin's own
// block before the FM gate can hand the oscillator a copy with the row at zero
// (keepIndexRow in osc_state.cpp). So with the knob at zero and an envelope patched
// into the mod index the routes follow the envelope, as the oscillator's FM does,
// whether FM is on or off.
//
// This hook writes nothing of the plugin's own. With the FM toggle off the oscillator
// is called with a gated copy of its input block, kept in the oscillator's entry
// (gatedInput in osc_state.cpp), and processVoice's block stays as the plugin filled
// it, just above this site (0x277c4): it is read once more after the oscillator call,
// by the modulation meter while the editor is open, and is to hold the mod index as
// the plugin laid it out. processVoice fills the rows anew on every call, so the copy
// is made on every call too.

extern "C" const float*
aalto2mod_on_voice_oscillator(const void* osc, const void* synth, const float* rows);

namespace aalto2mod {

const float*
onVoiceOscillator(const void* osc, const void* synth, const float* rows, const ml::Api& api)
{
    OscState* const acquired = acquireVoiceState(osc);
    if (acquired == nullptr) {
        return rows; // every entry is pinned by another invocation: dry, as stock
    }
    OscState& st = *acquired;
    refreshOscState(api, st, synth);
    // Before the oscillator is called, so that the AM route's vactrol in its after-core
    // hook and the timbre route's in its core-timbre hook move by their rates.
    tuneVactrols(st, oscillatorOneOverRate(osc), api);
    // Before the gate, and from the plugin's own block: the routes are to follow the
    // mod index as the patch left it, whether the gate zeroes the row for the oscillator
    // or lets it through.
    keepIndexRow(st, rows);
    const float* const block = gatedInput(st, rows);
    // After the gate, so the dump shows the rows as the oscillator receives them. The
    // index written to index_param.txt stays the store's: the knob, not the gated row.
    probe::dumpVoice(block, st.index);
    return block;
}

} // namespace aalto2mod

extern "C" const float*
aalto2mod_on_voice_oscillator(const void* osc, const void* synth, const float* rows)
{
    return aalto2mod::onVoiceOscillator(osc, synth, rows, aalto2mod::ml::pluginApi());
}
