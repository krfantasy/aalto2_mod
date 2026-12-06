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
