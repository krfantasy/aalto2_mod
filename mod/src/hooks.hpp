#pragma once

#include <cstdint>

namespace aalto2mod {

// One hook installation. The instruction word at `site` is replaced with a branch to a
// 16-byte veneer taken from the cave, and the veneer jumps to `stub`. `expectedWord` is
// the instruction that must already be at `site`: a different build is skipped, never
// patched. Addresses are runtime addresses; the unslided constants of aalto_build.hpp
// are turned into runtime ones with pluginImageBase() before they get here.
struct HookSpec {
    uintptr_t site;
    uint32_t expectedWord;
    const void* stub;
    const char* name;
};

// The code cave. `next` is where the next veneer goes and advances 16 bytes per
// installed hook; `end` is one past the last byte of the cave, so no veneer is written
// past the tail of __TEXT. Production sets it from b203::kCaveAddr and kCaveEnd.
struct Cave {
    uintptr_t next;
    uintptr_t end;
};

// The ARM64 B instruction that jumps from `from` to `to`: a 26-bit signed offset in
// 4-byte words. Throws std::invalid_argument when either address is not a multiple of
// 4 or the distance is below -(1 << 27) or above (1 << 27) - 4. Those two extremes are
// accepted: B encodes offsets of -2^25 through 2^25 - 1 words.
uint32_t encodeBranch(uintptr_t from, uintptr_t to);

// Replaces the word at spec.site with a branch to a fresh veneer at cave.next, and the
// veneer with a jump to spec.stub. Compares the site word first: when it does not
// match spec.expectedWord, nothing is touched, nothing is logged and false is returned;
// the caller logs the "skip <name>" summary. A cave without room for another 16-byte
// veneer is refused before any page is touched, with a log line. cave.next advances
// only after a successful install.
//
// A protection call that fails makes it return false, with a log line naming the call
// and the kernel's error, and leaves what it can of the pages as it found them: the
// site word goes back, and the site page is made executable again. A page whose
// executable protection the kernel refuses cannot be restored by this process; the
// log then says explicitly that it is left read-write and cannot run.
//
// Runs at library load only, never on the audio thread, so it may log.
bool installHook(const HookSpec& spec, Cave& cave);

// True when the two protection changes a hook needs can be made on the page that holds
// `address`: writable, and executable again afterwards. Tries them there and, when both
// work, leaves the page as it was; nothing is written. False, with a log line naming the
// failing change and its kernel error, when either fails. If the first change fails the
// page is untouched; if the kernel refuses the executable restore the page is left
// read-write and not executable, and the log says so.
//
// The load constructor runs this on the code cave before the first hook is installed,
// and installs none when it fails. The cave holds no code, so a failure there costs
// nothing; it would be the same failure on a site page, where it would leave code that
// cannot be executed.
//
// Runs at library load only, never on the audio thread, so it may log.
bool protectionChangesWork(uintptr_t address);

// The load address of the plugin's arm64 image in this process, or 0 when the plugin
// is not loaded. The image is recognized by its LC_UUID (b203::kArm64Uuid); when
// several images match, the one that depends on libaalto2mod.dylib wins, because only
// the modded copy of the plugin loads this dylib. The image's vmaddr is 0, so the
// header address is also the slide: base + unslid addresses the plugin's instructions.
uintptr_t pluginImageBase();

} // namespace aalto2mod
