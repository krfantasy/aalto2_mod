#include "osc_state.hpp"

#include "probe.hpp"

// The voice hook body. aalto2mod_stub_voice calls the extern "C" alias below, just
// before the plugin's own call of AaltoOscillator::operator() in processVoice, with
// the oscillator (`x19 + 0x160`, which is voice + 0x4b0), the synthesizer and the
// 8-row input buffer of the block.
//
// Audio thread: no allocation, no lock, no log, no throw, and nothing initialised
// here on the first call — the table is zero-initialised static storage claimed by
// one compare-exchange, its stale window was set by the load constructor, the
// parameter paths are compile-time constants and the plugin-call table was warmed
// by the load constructor. The one clock read of the audio path is made here, once
// per call, in stateFor: mach_absolute_time(), a counter register read in user
// space on this machine.
//
// Four voices pass here per 64-frame host block, from any number of plugin
// instances on parallel threads, so every value lives in the oscillator's own
// entry: there is nothing process-wide to race on.
//
// The one thing this hook changes in the plugin's own data is the oscillator's input
// block, and only when the FM toggle is off: applyFmGate zeroes its index row.
// processVoice fills that row anew on every call, just above this site (0x277c4),
// so the gate is applied on every call too. For sound the rows feed the oscillator
// call and nothing else: the only later reader of the gated row is the min/max
// metering that runs while the editor is open.

extern "C" void aalto2mod_on_voice_oscillator(const void* osc, const void* synth,
                                              float* rows);

namespace aalto2mod {

void onVoiceOscillator(const void* osc, const void* synth, float* rows) {
  OscState& st = stateFor(osc);
  refreshOscState(st, synth);
  applyFmGate(st, rows);
  // After the gate, so the dump shows the rows as the oscillator receives them. The
  // index written to index_param.txt stays the store's: the knob, not the gated row.
  probe::dumpVoice(rows, st.index);
}

}  // namespace aalto2mod

extern "C" void aalto2mod_on_voice_oscillator(const void* osc, const void* synth,
                                              float* rows) {
  aalto2mod::onVoiceOscillator(osc, synth, rows);
}
