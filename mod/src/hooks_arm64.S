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
// `add x0, x19, #0x160`, the `this` of the oscillator call) with a branch to a cave
// veneer, and the veneer jumps here. In AaltoSynth::processVoice, x22 is the
// AaltoSynth*, x19 the voice at +0x350 (so that x19 + 0x160 is the oscillator, at
// voice + 0x4b0), and just before this site the stock code zeroed v3..v7 and
// v16..v24 (the scratch state the oscillator call expects).
//
// The stock code around the site:
//     27c0c  add  x8, sp, #0x1000
//     27c10  add  x8, x8, #0x40         x8 = sp + 0x1040, the 2-row output buffer
//     27c14  add  x0, x19, #0x160       the site
//     27c18  add  x1, sp, #0x1000
//     27c1c  add  x1, x1, #0xd40        x1 = sp + 0x1d40, the 8 input rows
//     27c20  bl   AaltoOscillator::operator()
//     27c24  ldr  q0, [sp, #0x1040]
// The hook stands in for the two instructions that set x1 as well: the C entry returns
// the block the oscillator is to read, the stub moves it into x1, and the resume point
// is the call itself (kReturnVoice, 0x27c20). That is the one return point eight bytes
// past its site instead of four: the stock instructions in between would put the
// plugin's own block back into x1.
//
// Register state: x30 is dead at the site and at the resume point alike (processVoice
// saved its return address in its prologue, and the bl the stub resumes at sets it
// afresh), so the bl below may clobber it. x8 held sp + 0x1040, the 2-row output
// buffer the stock code prepared at 0x27c0c, and v3..v24 were zero; both are
// caller-saved, the C call below clobbers them, and both are redone afterwards.
// x0, x1 and x2 are only arguments and the result of the C call: x0 is redone below
// because the stock x0 is exactly x19 + 0x160, and x1 is whatever the C entry
// returned. Every other caller-saved register is dead across the oscillator call,
// which may clobber it, so the C call may too. x19, x22 and sp are callee-saved.
//
// The third argument is the plugin's 8-row input block, and the C entry only reads
// it. With the FM toggle off it returns another block, the copy in the oscillator's
// own state entry with row 3, the mod index, at zero (gatedInput in osc_state.cpp);
// with the toggle on it returns the plugin's block itself. The plugin's block is never
// written, on purpose: after the oscillator call processVoice reads it once more,
// for the modulation meter while the editor is open, and that meter is to see the mod
// index as the plugin laid it out. The stock code fills the rows anew on every call
// just above this site (0x277c4), so a copy is made on every call too.
    .align 2
    .globl _aalto2mod_stub_voice
_aalto2mod_stub_voice:
    // The displaced instruction, doubled as the hook's first argument (the osc).
    add     x0, x19, #0x160
    mov     x1, x22                  // the AaltoSynth*
    add     x2, sp, #1, lsl #12
    add     x2, x2, #0xd40           // sp + 0x1d40: the 8 input rows
    bl      _aalto2mod_on_voice_oscillator
    // The block the oscillator is to read comes back in x0 and goes to x1, where the
    // oscillator call takes it.
    mov     x1, x0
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
    // Resume at kReturnVoice (0x27c20), the oscillator call itself. The stock
    // instructions that set x1 (0x27c18, 0x27c1c) are not run.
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

// The timbre-meter hook stub. installHook replaces the word at kSiteTimbreMeter
// (0x2866c, `add x8, x8, #0xca8`) with a branch to a cave veneer, and the veneer jumps
// here. The site is in AaltoSynth::processVoice after its oscillator stage: the carrier
// is gated, the plugin's modulation meter has stored every pair it stores in this call,
// and the stock code is loading a table of constants for the gate that follows:
//     28668  adrp x8, 0x2d2000
//     2866c  add  x8, x8, #0xca8       the site
//     28670  ldp  q0, q1, [x8, #0x40]
// Every call of the function passes through the site once, be the oscillator called or
// skipped and the editor open or closed, and no branch leads into the stage or over it:
// the C entry tells the cases apart.
//
// Register state at the site:
// - x19 is the voice at + 0x350 and x22 the AaltoSynth*, both from the prologue (0x2227c,
//   0x22240) and not written again before the epilogue. Both are callee-saved, so the C
//   call leaves them alone. The oscillator is x19 + 0x160, as at the voice site.
// - x8 holds the adrp's result, which the displaced add needs: it is saved below and
//   restored. No vector register is live across the site: the first the stock code reads
//   are loaded at 0x28670, and the low halves of v8…v15 the C call keeps.
// - x30 is dead: processVoice saved its return address in its prologue, reloads it before
//   its ret, and calls on at 0x286ac before anything could read it. It is saved and
//   restored all the same, which also keeps sp 16-byte aligned for the C call.
// - The flags are not live either: the first conditional select after the site (0x286c8)
//   follows its own cmp.
//
// The second argument is x19 itself. From it the C entry finds the voice's editor byte
// and its timbre meter, and it may store one pair of floats there, nothing else.
    .align 2
    .globl _aalto2mod_stub_timbre_meter
_aalto2mod_stub_timbre_meter:
    // One 16-byte push, so sp stays 16-byte aligned for the C call.
    stp     x8, x30, [sp, #-16]!
    add     x0, x19, #0x160         // the oscillator
    mov     x1, x19                 // the voice at + 0x350
    bl      _aalto2mod_timbre_meter
    ldp     x8, x30, [sp], #16
    // The displaced instruction.
    add     x8, x8, #0xca8
    // Resume at kReturnTimbreMeter (0x28670).
    adrp    x16, _g_aalto2mod_timbre_meter_resume@PAGE
    ldr     x16, [x16, _g_aalto2mod_timbre_meter_resume@PAGEOFF]
    br      x16

// The AM-meter hook stub. installHook replaces the word at kSiteAmMeter (0x2017c,
// `ldrb w8, [x19, #0x1fc]`) with a branch to a cave veneer, and the veneer jumps here.
// The site is in AaltoSynth::processBlock, in the publisher's pass over the plugin's
// table: for an entry whose meter draws one voice it has just computed the pair of the
// entry's smoothed parameter signal into sp + 0x5c0 and sp + 0x5c4, and it is about to
// read the voice's editor byte before checking it and publishing the pair. No branch
// leads to 0x2017c or 0x20180: the pair is always stored just before the site and the
// cmp just after it follows the displaced load.
//
// Register state at the site:
// - x19 is the AaltoSynth*, from the prologue (0x1e4a4), and x27 the index of the table
//   entry the publisher is on (loaded at 0x1ffc8). Both are callee-saved, so the C call
//   leaves them alone. x20, x23 and x26, the rest of the publisher's live state, are
//   callee-saved too.
// - x30 holds processBlock's return address at the site; it is saved and restored, so
//   the bl may clobber it, and the push keeps sp 16-byte aligned for the C call.
// - x0, x1, x2 and x8 are caller-saved and dead at the site: the displaced load writes
//   w8, and the instructions after the resume point write x0, x1 and x2 before reading
//   them. No vector register is live, and the next instruction is a cmp that sets the
//   flags itself.
//
// The call's arguments: x0 the synthesizer, w1 the table entry's index, and x2 the
// address of the pair in the frame. After the push of x30, sp is 16 bytes below the
// frame the stock code sees, so sp + 0x5d0 is the pair at the original sp + 0x5c0.
// The C entry consumes the AM meter of each of the synthesizer's voices and, for the
// carrier's output level (entry 68), replaces the pair with the carrier amplitude range
// the AM route left; for every other entry it returns at once. Nothing else changes.
    .align 2
    .globl _aalto2mod_stub_am_meter
_aalto2mod_stub_am_meter:
    // One 16-byte push, so sp stays 16-byte aligned for the C call.
    str     x30, [sp, #-16]!
    mov     x0, x19                  // the synthesizer
    mov     w1, w27                  // the table entry index
    add     x2, sp, #0x5d0           // the pair at the frame's sp + 0x5c0
    bl      _aalto2mod_am_meter
    ldr     x30, [sp], #16
    // The displaced instruction: the editor byte the publisher checks.
    ldrb    w8, [x19, #0x1fc]
    // Resume at kReturnAmMeter (0x20180).
    adrp    x16, _g_aalto2mod_am_meter_resume@PAGE
    ldr     x16, [x16, _g_aalto2mod_am_meter_resume@PAGEOFF]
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

// The move-list hook stub. installHook replaces the word at kSiteMoveList (0x73324,
// `stp d11, d10, [sp, #-0x80]!`, the first instruction of AaltoSynthView::setupWidgets)
// with a branch to a cave veneer, and the veneer jumps here. makeWidgets calls
// setupWidgets once, as its last act (0x793a8), just after it stored the list of
// parameter paths that the popups' arrows step through (0x7870c–0x78714); no other
// call or branch in the slice reaches the function's entry. The hook runs once per
// plugin instance, when the editor is first built. That is the GUI thread: the C entry
// may allocate and log.
//
// Register state at the site, which is the entry of the function:
// - x0 is the view, the function's only argument. It is saved below and restored: the
//   C entry takes it too, and its result in x0 is nothing.
// - x30 is the return address into makeWidgets (0x793ac), live at the entry of any
//   function. It is saved below and restored, so the bl in between may clobber it.
// - Every other caller-saved register belongs to makeWidgets, which is done with them:
//   after the call it loads x8 and x9 afresh (0x793ac, 0x793b0), compares, and then
//   restores its callee-saved registers from its own frame. It reads no vector register
//   either, and its first branch follows its own cmp. The callee-saved registers are
//   the C entry's to leave alone, and the stock state of them reaches setupWidgets
//   as it should: its prologue below the resume point saves whatever they hold.
// - sp is 16-byte aligned, as at any function entry, and the push below keeps it so.
    .align 2
    .globl _aalto2mod_stub_move_list
_aalto2mod_stub_move_list:
    // One 16-byte push, so sp stays 16-byte aligned for the C entry. x0 still holds
    // the view for the call.
    stp     x0, x30, [sp, #-16]!
    bl      _onSetupWidgets
    ldp     x0, x30, [sp], #16
    // The displaced instruction: the first push of the prologue.
    stp     d11, d10, [sp, #-0x80]!
    // Resume at kReturnMoveList (0x73328).
    adrp    x16, _g_aalto2mod_move_list_resume@PAGE
    ldr     x16, [x16, _g_aalto2mod_move_list_resume@PAGEOFF]
    br      x16
