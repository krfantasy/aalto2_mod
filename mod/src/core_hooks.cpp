#include "osc_state.hpp"

#include "probe.hpp"

// The after-core hook body. aalto2mod_stub_after_core calls the extern "C" alias
// below after each processCore call of AaltoOscillator::operator() returns — two per
// oscillator invocation — with the carrier buffer the core wrote, the in7 row (the
// anchor of the frame layout), the modulator buffer, the frame's sp and the
// oscillator itself: x22 at the site, the same pointer the voice hook refreshed the
// entry with.
//
// Two things happen here, in this order. The probe dump, when the probe is on: first,
// so that it shows the carrier as the core wrote it. Then the AM route: with the
// oscillator's AM toggle on, the carrier is crossfaded in place toward the carrier
// times the modulator, as deep as the mod index knob stands (applyAm in dsp.cpp). The
// crossfade factor lives in the oscillator's own entry, so it ramps in and out over
// about 8 ms and every oscillator of every instance fades on its own.
//
// With AM off, the default, and no crossfade left to fade out, nothing is written:
// the call looks the entry up, reads its three values and returns.
//
// Audio thread: no allocation, no lock, no log, no throw.

extern "C" void aalto2mod_after_core(float* carrier, const float* in7,
                                     const float* mod, const void* frameSp,
                                     const void* osc);

namespace aalto2mod {

void afterCore(float* carrier, const float* in7, const float* mod,
               const void* frameSp, const void* osc) {
  (void)in7;  // the dump reads the sibling rows from frameSp's fixed offsets
  OscState& st = stateFor(osc);
  if (probe::enabled()) {
    probe::dumpCore(frameSp, carrier, mod, st.index);
  }

  const bool enabled = st.am >= 0.5f;
  const float depth = depthFromIndex(st.index);
  // The route runs while it is on with a depth to modulate at, and for as long as its
  // crossfade is still fading back to dry: after the toggle went off, or the knob came
  // down to zero. Any other time it would leave the carrier as it is, so it does.
  const bool running = (enabled && depth > 0.f) || st.amSmoother.y != 0.f;
  if (!running) {
    return;
  }
  applyAm(carrier, mod, depth, enabled ? 1.f : 0.f, st.amSmoother);
}

}  // namespace aalto2mod

extern "C" void aalto2mod_after_core(float* carrier, const float* in7,
                                     const float* mod, const void* frameSp,
                                     const void* osc) {
  aalto2mod::afterCore(carrier, in7, mod, frameSp, osc);
}
