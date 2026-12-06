#pragma once

#include <cstdint>

namespace aalto2mod {

// One hook installation. The instruction word at `site` is replaced with a branch to a
// 16-byte veneer taken from the cave, and the veneer jumps to `stub`. `expectedWord` is
// the instruction that must already be at `site`: a different build is skipped, never
// patched. Addresses are runtime addresses; the plan's unslided constants are turned
// into runtime ones with pluginImageBase() before they get here.
struct HookSpec {
  uintptr_t site;
  uint32_t expectedWord;
  const void* stub;
  const char* name;
};

// The code cave. `next` is where the next veneer goes and advances 16 bytes per
// installed hook. Production starts it at pluginImageBase() + b203::kCaveAddr.
struct Cave {
  uintptr_t next;
};

// The ARM64 B instruction that jumps from `from` to `to`: a 26-bit signed offset in
// 4-byte words. Throws std::invalid_argument when either address is not a multiple of
// 4 or the distance is below -(1 << 27) or above (1 << 27) - 4. Those two extremes are
// accepted: B encodes offsets of -2^25 through 2^25 - 1 words.
uint32_t encodeBranch(uintptr_t from, uintptr_t to);

// Replaces the word at spec.site with a branch to a fresh veneer at cave.next, and the
// veneer with a jump to spec.stub. Compares the site word first: when it does not
// match spec.expectedWord, nothing is touched, "skip <name>" is logged and false is
// returned. cave.next advances only after a successful install.
//
// Runs at library load only, never on the audio thread, so it may log.
bool installHook(const HookSpec& spec, Cave& cave);

// The load address of the plugin's arm64 image in this process, or 0 when the plugin
// is not loaded. The image is recognized by its LC_UUID (b203::kArm64Uuid); when
// several images match, the one that depends on libaalto2mod.dylib wins, because only
// the modded copy of the plugin loads this dylib. The image's vmaddr is 0, so the
// header address is also the slide: base + unslid addresses the plugin's instructions.
uintptr_t pluginImageBase();

}  // namespace aalto2mod
