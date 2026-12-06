#include "osc_state.hpp"

#include "probe.hpp"

// The voice hook body. aalto2mod_stub_voice calls the extern "C" alias below, just
// before the plugin's own call of AaltoOscillator::operator() in processVoice, with
// the oscillator (`voice + 0x160`), the synthesizer and the 8-row input buffer of
// the block.
//
// Audio thread: no allocation, no lock, no log, no throw, and nothing initialised
// here on the first call — the table is zero-initialised static storage claimed by
// one compare-exchange, the parameter paths are compile-time constants and the
// plugin-call table was warmed by the load constructor.
//
// Four voices pass here per 64-frame host block, from any number of plugin
// instances on parallel threads, so every value lives in the oscillator's own
// entry: there is nothing process-wide to race on.

extern "C" void aalto2mod_on_voice_oscillator(const void* osc, const void* synth,
                                              const void* rows);

namespace aalto2mod {

void onVoiceOscillator(const void* osc, const void* synth, const void* rows) {
  OscState& st = stateFor(osc);
  refreshOscState(st, synth);
  probe::dumpVoice(rows, st.index);
}

}  // namespace aalto2mod

extern "C" void aalto2mod_on_voice_oscillator(const void* osc, const void* synth,
                                              const void* rows) {
  aalto2mod::onVoiceOscillator(osc, synth, rows);
}
