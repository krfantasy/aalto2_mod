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
// x22 is the AaltoSynth*, x19 the voice at +0x350 (so that x19 + 0x160 is the
// oscillator, at voice + 0x4b0), and just before this site the stock code zeroed
// v3..v7 and v16..v24 (the scratch state the oscillator call expects).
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

// The core-timbre hook stub. installHook replaces the word at kSiteCoreTimbre
// (0x17674c, `stp w13, w12, [x21]`, right after the first loop of
// AaltoOscillator::processCore) with a branch to a cave veneer, and the veneer jumps
// here. The site runs once per processCore call: the loop before it branches back
// only to its own head, the function's three other loops lie past the site, and no
// branch after it leads back over it.
//
// Register state at this site:
// - x21 is the oscillator (`this`) and x22 its second argument, in2: the timbre
//   buffer, 64 samples the oscillator's resampler drew for this call. Both are
//   callee-saved, so the C call leaves them alone. in2 is never read through x2
//   again (x2 is plain scratch further down), so the buffer comes from x22.
// - x9 is the `out` argument: the buffer the loop has just filled with this
//   half-block's modulator (0x1766d8), the same pointer the after-core stub passes as
//   the modulator. It is dead at the site: the next stock instruction that touches x9
//   writes it (0x1769cc).
// - Live across the site, and so saved below: x1 and x4 (in1 and in4, first read at
//   0x176750 and 0x17690c), x8 (the loop counter, which the instruction before the
//   site set to 0 and 0x177384 reads), and w13, w12: the two phase accumulators, which
//   the displaced store writes back into the oscillator. x0, x2, x3, x5..x7, x10, x11
//   and x14..x17 are written before they are read after the resume point, and no
//   vector register is live.
// - x30 is dead: processCore saved its return address in its prologue, reloads it
//   before its ret, and calls SquareShaper twice further down, so the bl below may
//   clobber it. The flags are not live either: the first conditional branch after the
//   site follows its own cmp.
//
// The first argument is the timbre buffer, and the C entry may rewrite it in place:
// with the timbre toggle on it adds the modulator to every sample (applyTimbreMod in
// dsp.cpp). The core first reads the buffer at 0x176aa8, past the resume point, and
// the resampler draws it anew for every call, so the edit reaches the core and only
// this call.
    .align 2
    .globl _aalto2mod_stub_core_timbre
_aalto2mod_stub_core_timbre:
    // Three 16-byte pushes, so sp stays 16-byte aligned for the C call.
    stp     x12, x13, [sp, #-16]!   // the phase accumulators of the displaced store
    stp     x1, x4,   [sp, #-16]!   // in1 and in4
    str     x8,       [sp, #-16]!   // the loop counter
    mov     x0, x22                  // in2: the timbre buffer
    mov     x1, x9                   // the modulator buffer
    mov     x2, x21                  // the oscillator
    bl      _aalto2mod_core_timbre
    ldr     x8,       [sp], #16
    ldp     x1, x4,   [sp], #16
    ldp     x12, x13, [sp], #16
    // The displaced instruction.
    stp     w13, w12, [x21]
    // Resume at kReturnCoreTimbre (0x176750).
    adrp    x16, _g_aalto2mod_core_timbre_resume@PAGE
    ldr     x16, [x16, _g_aalto2mod_core_timbre_resume@PAGEOFF]
    br      x16

// The osc-ui hook stub. installHook replaces the word at kSiteOscUi (0x6b7dc,
// `ldur x8, [x29, #-0xa8]`, the stack-protector load at the single normal exit of
// AaltoSynthView::makeOscWidgets) with a branch to a cave veneer, and the veneer jumps
// here. It runs once per plugin instance, when the editor is first built and every
// stock widget of the oscillator panel exists. That is the GUI thread: the C entry may
// allocate and log.
//
// Register state at this site:
// - x19 is the view and x20 points to the 24-byte ml::Rect of the section, in cells.
//   makeOscWidgets sets both in its prologue (0x689e8, 0x689ec) and never reassigns
//   them. Both are callee-saved, so the C entry leaves them alone, as it does x29, the
//   frame pointer the displaced load reads through.
// - At the resume point (0x6b7e0) the stock code writes x9 before it reads it, sets
//   the flags with its own cmp before its one branch, and reads no vector register. The
//   only register it needs is x8, which the displaced load supplies, and sp, which the
//   push below and its pop leave where it was.
// - x30 holds the return address of the call at 0x6b7d8, and nothing reads it again:
//   the epilogue reloads it from [sp + 0x90] (0x6b7fc) before its ret, so the bl below
//   may clobber it. It is saved and restored all the same: the resume point then sees
//   exactly the stock register state, and the stub depends on no reading of the
//   epilogue.
    .align 2
    .globl _aalto2mod_stub_osc_ui
_aalto2mod_stub_osc_ui:
    // One 16-byte push, so sp stays 16-byte aligned for the C entry.
    str     x30, [sp, #-16]!
    mov     x0, x19                  // the view
    mov     x1, x20                  // the ml::Rect of the oscillator section
    bl      _onOscWidgets
    ldr     x30, [sp], #16
    // The displaced instruction: the stack canary the code after us compares.
    ldur    x8, [x29, #-0xa8]
    // Resume at kReturnOscUi (0x6b7e0).
    adrp    x16, _g_aalto2mod_osc_ui_resume@PAGE
    ldr     x16, [x16, _g_aalto2mod_osc_ui_resume@PAGEOFF]
    br      x16
