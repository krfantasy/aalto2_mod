// The hook target the installHook test installs. It increments hooks_test_counter,
// sets w0 to 7 (mov w0, #7, word 0x528000e0) and jumps to the return address the test
// has stored in hooks_test_return_target. x16 and x17 are the intra-call scratch
// registers, so clobbering them is allowed anywhere.
    .text
    .align 2
    .globl _hooks_test_stub
_hooks_test_stub:
    adrp    x16, _hooks_test_counter@PAGE
    ldr     w17, [x16, _hooks_test_counter@PAGEOFF]
    add     w17, w17, #1
    str     w17, [x16, _hooks_test_counter@PAGEOFF]
    mov     w0, #7
    adrp    x16, _hooks_test_return_target@PAGE
    ldr     x17, [x16, _hooks_test_return_target@PAGEOFF]
    br      x17

// A do-nothing landing point the test stores into hooks_test_return_target: only a
// ret, so the stub's w0 reaches the caller of the patched site untouched.
    .align 2
    .globl _hooks_test_return_here
_hooks_test_return_here:
    ret
