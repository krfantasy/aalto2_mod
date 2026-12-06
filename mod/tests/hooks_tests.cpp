#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "hooks.hpp"

#include <libkern/OSCacheControl.h>
#include <sys/mman.h>

#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>

// The state behind hooks_test_stub and the stub itself, C linkage so that the assembly
// file references the plain names.
extern "C" {
uint32_t hooks_test_counter = 0;           // incremented once per stub call
void* hooks_test_return_target = nullptr;  // where the stub jumps when it is done
void hooks_test_stub();
void hooks_test_return_here();
}

// The tests below call the brief's names unqualified.
using aalto2mod::Cave;
using aalto2mod::HookSpec;
using aalto2mod::encodeBranch;
using aalto2mod::installHook;
using aalto2mod::pluginImageBase;

TEST(encodeBranch_matches_the_arm64_encoding) {
  // The brief wrote 0x141B82C9 here, which contradicts its own comment: Apple's
  // assembler and disassembler both give 0x14000000 | 0xB82C9 == 0x140B82C9 for a
  // branch from 0x17665C to 0x457180.
  CHECK_EQ(encodeBranch(0x17665C, 0x457180), 0x140B82C9u);   // (0x457180 - 0x17665C) >> 2 == 0xB82C9
  CHECK_EQ(encodeBranch(0x457180, 0x457180), 0x14000000u);
}

TEST(encodeBranch_rejects_out_of_range_or_misaligned) {
  bool threw = false;
  try {
    static_cast<void>(encodeBranch(0x1000, 0x1000 + (1u << 27)));
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  CHECK(threw);
  threw = false;
  try {
    static_cast<void>(encodeBranch(0x1000, 0x1002));
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  CHECK(threw);
}

TEST(encodeBranch_accepts_the_exact_range_boundaries) {
  // The extremes the amended contract accepts, pinned against the assembler's words:
  // b . - 0x8000000 is 16000000, b . + 0x7fffffc is 15ffffff. The most negative offset
  // -2^25 words is accepted, one word further throws.
  const uintptr_t from = uintptr_t{1} << 40;
  CHECK_EQ(encodeBranch(from, from - (uintptr_t{1} << 27)), 0x16000000u);
  CHECK_EQ(encodeBranch(from, from + ((uintptr_t{1} << 27) - 4)), 0x15FFFFFFu);
  bool threw = false;
  try {
    static_cast<void>(encodeBranch(from, from - (uintptr_t{1} << 27) - 4));
  } catch (const std::invalid_argument&) {
    threw = true;
  }
  CHECK(threw);
}

TEST(installHook_patches_the_site_and_runs_the_stub) {
  // One 16 KiB page as a stand-in for the plugin's text: mapped read-write, the code
  // written, then switched to read-execute, never read-write-execute (arm64 macOS is
  // write-xor-execute; installHook uses the copy-on-write protection calls itself).
  void* const page = mmap(nullptr, 16384, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANON, -1, 0);
  CHECK(page != MAP_FAILED);
  if (page == MAP_FAILED) return;
  const uintptr_t pageAddress = reinterpret_cast<uintptr_t>(page);
  const uintptr_t veneerAddress = pageAddress + 0x800;
  volatile uint32_t* const words = static_cast<volatile uint32_t*>(page);
  words[0] = 0x528000e0u;  // mov w0, #7: the function the hook replaces
  words[1] = 0xd65f03c0u;  // ret
  sys_icache_invalidate(page, 8);
  CHECK_EQ(mprotect(page, 16384, PROT_READ | PROT_EXEC), 0);

  hooks_test_counter = 0;
  hooks_test_return_target = reinterpret_cast<void*>(&hooks_test_return_here);
  Cave cave{veneerAddress};
  const HookSpec spec{pageAddress, 0x528000e0u,
                      reinterpret_cast<const void*>(&hooks_test_stub), "test"};

  CHECK(installHook(spec, cave));

  // The site is a branch now, the veneer literal holds the stub address.
  const uint32_t siteWord = words[0];
  CHECK_EQ(siteWord >> 26, 0x05u);
  const uint64_t veneerLiteral =
      *reinterpret_cast<volatile uint64_t*>(veneerAddress + 8);
  CHECK_EQ(veneerLiteral, reinterpret_cast<uint64_t>(&hooks_test_stub));

  const int result = reinterpret_cast<int (*)()>(pageAddress)();
  CHECK_EQ(result, 7);
  CHECK_EQ(hooks_test_counter, 1u);
  CHECK_EQ(cave.next, veneerAddress + 16);

  munmap(page, 16384);
}

TEST(installHook_skips_and_reports_on_word_mismatch) {
  void* const page = mmap(nullptr, 16384, PROT_READ | PROT_WRITE,
                          MAP_PRIVATE | MAP_ANON, -1, 0);
  CHECK(page != MAP_FAILED);
  if (page == MAP_FAILED) return;
  volatile uint32_t* const words = static_cast<volatile uint32_t*>(page);
  words[0] = 0x528000e0u;

  const char* logPath = "/tmp/aalto2mod_hooks_test.log";
  setenv("AALTO2MOD_LOG", logPath, 1);
  remove(logPath);

  Cave cave{reinterpret_cast<uintptr_t>(page) + 0x800};
  const HookSpec spec{reinterpret_cast<uintptr_t>(page), 0xffffffffu,
                      nullptr, "test-mismatch"};
  CHECK(!installHook(spec, cave));
  CHECK_EQ(words[0], 0x528000e0u);
  CHECK_EQ(cave.next, reinterpret_cast<uintptr_t>(page) + 0x800);
  CHECK_EQ(readFile(logPath), std::string("skip test-mismatch\n"));

  munmap(page, 16384);
}

TEST(pluginImageBase_is_zero_without_the_plugin_loaded) {
  CHECK_EQ(pluginImageBase(), uintptr_t{0});
}
