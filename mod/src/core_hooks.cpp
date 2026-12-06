#include "osc_state.hpp"

#include "aalto_build.hpp"
#include "probe.hpp"

// The after-core hook body. aalto2mod_stub_after_core calls the extern "C" alias
// below after each processCore call of AaltoOscillator::operator() returns — two
// per oscillator invocation — with the carrier buffer the core wrote, the in7 row
// (the anchor of the frame layout), the modulator buffer and the frame's sp.
//
// In this task it only dumps. The FM gate and the timbre route of the later tasks
// take over from here; Task 9 gives this function the oscillator as an argument,
// as osc_state.hpp documents.
//
// Audio thread: no allocation, no lock, no log, no throw; when the probe is off the
// call returns after one tested branch.

extern "C" void aalto2mod_after_core(float* carrier, const float* in7,
                                     const float* mod, const void* frameSp);

namespace aalto2mod {

void afterCore(float* carrier, const float* in7, const float* mod,
               const void* frameSp) {
  (void)in7;  // the dumps read the sibling rows from frameSp's fixed offsets
  if (!probe::enabled()) {
    return;
  }
  // Until Task 9 passes the oscillator, it is where operator() kept it for its own
  // processCore calls: the same pointer the voice hook claimed the entry with.
  const auto* frame = static_cast<const unsigned char*>(frameSp);
  const void* const osc =
      *reinterpret_cast<const void* const*>(frame + b203::kOscFrameThis);
  probe::dumpCore(frameSp, carrier, mod, stateFor(osc).index);
}

}  // namespace aalto2mod

extern "C" void aalto2mod_after_core(float* carrier, const float* in7,
                                     const float* mod, const void* frameSp) {
  aalto2mod::afterCore(carrier, in7, mod, frameSp);
}
