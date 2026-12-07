#include "osc_state.hpp"

#include "probe.hpp"

// The hook bodies that work on the buffers of one AaltoOscillator::processCore call:
// the after-core hook and the core-timbre hook. The extern "C" aliases at the end of
// the file are what the two stubs in hooks_arm64.S call.
//
// Both hooks find their oscillator's entry with lookupState, and never claim one. The
// voice hook of the same oscillator invocation claimed or refreshed the entry a moment
// before, and it is the only hook that writes the table or reads the clock. An
// oscillator without an entry, which only the all-fresh overflow of the table can
// bring about (osc_state.hpp), makes a hook return at once: nothing is written to its
// buffer.
//
// The after-core hook body. aalto2mod_stub_after_core calls it after each processCore
// call of AaltoOscillator::operator() returns — two per oscillator invocation — with
// the carrier buffer the core wrote, the in7 row (the anchor of the frame layout), the
// modulator buffer, the frame's sp and the oscillator itself: x22 at the site, the
// same pointer the voice hook refreshed the entry with.
//
// Two things happen here, in this order. The probe dump, when the probe is on: first,
// so that it shows the carrier as the core wrote it. Then the AM route: with the
// oscillator's AM toggle on, the carrier is crossfaded in place toward the carrier
// times the modulator, as deep as the mod index knob stands (applyAm in dsp.cpp). The
// crossfade factor lives in the oscillator's own entry, so it ramps in and out over
// about 8 ms and every oscillator of every instance fades on its own.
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
// The sweep's factor lives in the oscillator's own entry, like the AM crossfade, so it
// ramps in and out over about 8 ms and every oscillator sweeps on its own. The core
// reads the buffer only after the site, and the resampler draws it anew for every
// call, so the edit reaches the core and nothing else.
//
// With timbre off, the default, and no sweep left to fade out, nothing is written:
// the core consumes the buffer exactly as the resampler drew it.
//
// Audio thread: no allocation, no lock, no log, no throw.

extern "C" void aalto2mod_after_core(float* carrier, const float* in7,
                                     const float* mod, const void* frameSp,
                                     const void* osc);
extern "C" void aalto2mod_core_timbre(float* timbreArg, const float* mod,
                                       const void* osc);

namespace aalto2mod {

void afterCore(float* carrier, const float* in7, const float* mod,
               const void* frameSp, const void* osc) {
  (void)in7;  // the dump reads the sibling rows from frameSp's fixed offsets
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
  const bool running = (enabled && depth > 0.f) || st->amSmoother.y != 0.f;
  if (!running) {
    return;
  }
  applyAm(carrier, mod, depth, enabled ? 1.f : 0.f, st->amSmoother);
}

void timbreMod(float* timbreArg, const float* mod, const void* osc) {
  OscState* const st = lookupState(osc);
  if (st == nullptr) {
    return;
  }
  const bool enabled = st->timbreMod >= 0.5f;
  const float depth = depthFromIndex(st->index);
  // The route runs while it is on with a depth to modulate at, and for as long as its
  // sweep is still fading back to the knob: after the toggle went off, or the knob came
  // down to zero. Any other time it would leave the timbre as it is, so it does.
  const bool running = (enabled && depth > 0.f) || st->tmSmoother.y != 0.f;
  if (!running) {
    return;
  }
  applyTimbreMod(timbreArg, mod, depth, enabled ? 1.f : 0.f, st->tmSmoother);
}

}  // namespace aalto2mod

extern "C" void aalto2mod_after_core(float* carrier, const float* in7,
                                     const float* mod, const void* frameSp,
                                     const void* osc) {
  aalto2mod::afterCore(carrier, in7, mod, frameSp, osc);
}

extern "C" void aalto2mod_core_timbre(float* timbreArg, const float* mod,
                                       const void* osc) {
  aalto2mod::timbreMod(timbreArg, mod, osc);
}
