// The entry stub of the params hook. installHook replaces the word at kSiteParams
// (0x8450, `ldp x19, x20, [sp, #0xd8]`) with a branch to a cave veneer, and the
// veneer jumps here. AaltoSynth's constructor has just called buildSynthParameters(),
// which left the description vector (three raw pointers) at sp + 0xd8; the loop that
// follows walks it from x19 to x20 and registers every description.
//
// x30 is dead at this site: the constructor saved its own return address in its
// prologue and issues more bl calls after the hook point, so the bl below may
// clobber it.
    .text
    .align 2
    .globl _aalto2mod_stub_ctor
_aalto2mod_stub_ctor:
    // Hand the constructor's description vector to the C entry, which appends the
    // three mod parameters. It runs on the loading thread and may allocate.
    add     x0, sp, #0xd8
    bl      _onCtorParams
    // The displaced instruction: the loop bounds, now three entries longer.
    ldp     x19, x20, [sp, #0xd8]
    // Resume where the plugin goes on. The address is rebased on the plugin's load
    // address, which is random per run, so it comes from the 64-bit global that
    // mod_main.cpp fills in before installing the hook — never from movz/movk
    // immediates baked in at build time.
    adrp    x16, _g_aalto2mod_params_resume@PAGE
    ldr     x16, [x16, _g_aalto2mod_params_resume@PAGEOFF]
    br      x16

// The voice hook stub. installHook replaces the word at kSiteVoice (0x27c14,
// `add x0, x19, #0x160`, the `this` of the oscillator call at 0x27c20) with a
// branch to a cave veneer, and the veneer jumps here. In AaltoSynth::processVoice,
// x22 is the AaltoSynth*, x19 the voice, and just before this site the stock code
// zeroed v3..v7 and v16..v24 (the scratch state the oscillator call expects).
//
// Register state at this site: x30 is dead (processVoice saved its return address
// in its prologue), so the bl below may clobber it; x8 held sp + 0x1040, the 2-row
// output buffer the stock code prepared at 0x27c0c; v3..v24 were zero. All three
// are caller-saved, so the C call below clobbers them and everything is redone
// afterwards. x1 and x2 are only arguments of the C call: the stock code at the
// resume point (0x27c18) sets x1 itself, and x0 is redone below because the stock
// x0 is exactly x19 + 0x160.
//
// The third argument is the oscillator's 8-row input block, and the C entry may
// write to it: with the FM toggle off the hook zeroes its row 3, the mod index
// (applyFmGate in osc_state.cpp), before the stock oscillator call at 0x27c20 reads
// the block. The stock code fills the rows anew on every call just above this site.
    .align 2
    .globl _aalto2mod_stub_voice
_aalto2mod_stub_voice:
    // The displaced instruction, doubled as the hook's first argument (the osc).
    add     x0, x19, #0x160
    mov     x1, x22                  // the AaltoSynth*
    add     x2, sp, #1, lsl #12
    add     x2, x2, #0xd40           // sp + 0x1d40: the 8 input rows
    bl      _aalto2mod_on_voice_oscillator
    // The call clobbered x0 and x8: redo both.
    add     x0, x19, #0x160
    add     x8, sp, #1, lsl #12
    add     x8, x8, #0x40            // sp + 0x1040: the 2-row output buffer
    // The fourteen zeroed scratch vector registers, again: the state at 0x27c20
    // must equal the stock state.
    movi    v3.2d, #0
    movi    v4.2d, #0
    movi    v5.2d, #0
    movi    v6.2d, #0
    movi    v7.2d, #0
    movi    v16.2d, #0
    movi    v17.2d, #0
    movi    v18.2d, #0
    movi    v19.2d, #0
    movi    v20.2d, #0
    movi    v21.2d, #0
    movi    v22.2d, #0
    movi    v23.2d, #0
    movi    v24.2d, #0
    // Resume at kReturnVoice (0x27c18), which sets x1 for the oscillator call.
    adrp    x16, _g_aalto2mod_voice_resume@PAGE
    ldr     x16, [x16, _g_aalto2mod_voice_resume@PAGEOFF]
    br      x16

// The after-core hook stub. installHook replaces the word at kSiteAfterCore
// (0x17a66c, `mov w9, #0`, the instruction after the processCore call of
// AaltoOscillator::operator()) with a branch to a cave veneer, and the veneer jumps
// here. That call sits in a two-iteration loop, once per half-block, so this site
// runs after each of an oscillator invocation's two processCore calls.
//
// At this site x30 is dead (the site is right after a bl), and at the resume point
// (0x17a670) every register use is a load first — q0/q1 from sp, x8 from
// [sp + 0x4b0], x23/x10 from [sp + 0x28] — except the displaced w9, which the
// stock instruction sets; everything else live is callee-saved. x22 is one of those:
// the stock code loaded the oscillator into it just above the call (0x17a664), so it
// is the oscillator here, the C call leaves it alone, and the stock code reads it
// again after the resume point (0x17a700). It goes to the C entry as the fifth
// argument: the owner of the state entry, the same pointer the voice hook used.
//
// The first argument, the carrier, is the buffer the core has just written, and the
// C entry may rewrite it in place: with the AM toggle on it crossfades the carrier
// toward the carrier times the modulator (applyAm in dsp.cpp). Nothing of the stock
// code reads that buffer before the resume point.
    .align 2
    .globl _aalto2mod_stub_after_core
_aalto2mod_stub_after_core:
    add     x0, sp, #1, lsl #12
    add     x0, x0, #0x560           // sp + 0x1560: the carrier
    add     x1, sp, #0xb60           // sp + 0xb60: in7, the frame layout's anchor
    ldr     x2, [sp, #0x4d0]         // the modulator buffer pointer
    mov     x3, sp                   // the frame, for the fixed offsets
    mov     x4, x22                  // the oscillator
    bl      _aalto2mod_after_core
    // The displaced instruction.
    mov     w9, #0
    // Resume at kReturnAfterCore (0x17a670).
    adrp    x16, _g_aalto2mod_after_core_resume@PAGE
    ldr     x16, [x16, _g_aalto2mod_after_core_resume@PAGEOFF]
    br      x16
