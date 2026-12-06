#include "osc_state.hpp"

#include "probe.hpp"

// The after-core hook body. aalto2mod_stub_after_core calls the extern "C" alias
// below, just after the second processCore call of AaltoOscillator::operator()
// returns, with the carrier buffer the core wrote, the in7 row (the anchor of the
// frame layout), the modulator buffer and the frame's sp.
//
// In this task it only dumps. The FM gate and the timbre route of the later tasks
// take over from here.
//
// Audio thread: no allocation, no lock, no log, no throw; when the probe is off the
// call returns after one tested branch.

extern "C" void aalto2mod_after_core(float* carrier, const float* in7,
                                     const float* mod, const void* frameSp);

namespace aalto2mod {

void afterCore(float* carrier, const float* in7, const float* mod,
               const void* frameSp) {
  (void)in7;  // the dumps read the sibling rows from frameSp's fixed offsets
  probe::dumpCore(frameSp, carrier, mod, g_aalto2mod_current.index);
}

}  // namespace aalto2mod

extern "C" void aalto2mod_after_core(float* carrier, const float* in7,
                                     const float* mod, const void* frameSp) {
  aalto2mod::afterCore(carrier, in7, mod, frameSp);
}
