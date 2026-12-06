#include "osc_state.hpp"

#include "probe.hpp"

// The voice hook body. aalto2mod_stub_voice calls the extern "C" alias below, just
// before the plugin's own call of AaltoOscillator::operator() in processVoice, with
// the oscillator (`voice + 0x160`), the synthesizer and the 8-row input buffer of
// the block.
//
// Audio thread: no allocation, no lock, no log, no throw, and nothing initialised
// here on the first call — the table and g_aalto2mod_current are static storage,
// the parameter paths are compile-time constants and the plugin-call table was
// warmed by the load constructor.

extern "C" void aalto2mod_on_voice_oscillator(const void* osc, const void* synth,
                                              const void* rows);

namespace aalto2mod {

void onVoiceOscillator(const void* osc, const void* synth, const void* rows) {
  // The entry now exists and remembers this oscillator; the later tasks hang their
  // per-voice working state next to the pointer. This task only refreshes the knob
  // values and dumps.
  stateFor(osc);

  refreshOscState(g_aalto2mod_current, synth);
  g_aalto2mod_current.osc = osc;

  probe::dumpVoice(rows, g_aalto2mod_current.index);
}

}  // namespace aalto2mod

extern "C" void aalto2mod_on_voice_oscillator(const void* osc, const void* synth,
                                              const void* rows) {
  aalto2mod::onVoiceOscillator(osc, synth, rows);
}
