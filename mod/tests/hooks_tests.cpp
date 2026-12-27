#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "hooks.hpp"

#include <libkern/OSCacheControl.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>
#include <sys/mman.h>

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>

// The state behind hooks_test_stub and the stub itself, C linkage so that the assembly
// file references the plain names.
extern "C" {
uint32_t hooks_test_counter = 0;          // incremented once per stub call
void* hooks_test_return_target = nullptr; // where the stub jumps when it is done
void hooks_test_stub();
void hooks_test_return_here();
}

using aalto2mod::Cave;
using aalto2mod::encodeBranch;
using aalto2mod::HookSpec;
using aalto2mod::installHook;
using aalto2mod::pluginImageBase;
using aalto2mod::protectionChangesWork;

namespace {

// The size of a page on this machine, the unit of every protection change.
constexpr size_t kPageSize = 16384;
// mov w0, #7: the word at the site, and the word the hook has to find there.
constexpr uint32_t kMovW0Seven = 0x528000e0u;

// What the kernel says of the page at `address`: "read", "write" and "execute" as the
// current protection of its region stands, or "not mapped".
std::string protectionOf(uintptr_t address)
{
    mach_vm_address_t start = address;
    mach_vm_size_t size = 0;
    vm_region_basic_info_data_64_t info{};
    mach_msg_type_number_t count = VM_REGION_BASIC_INFO_COUNT_64;
    mach_port_t object = MACH_PORT_NULL;
    const kern_return_t kr = mach_vm_region(
        mach_task_self(), &start, &size, VM_REGION_BASIC_INFO_64,
        reinterpret_cast<vm_region_info_t>(&info), &count, &object
    );
    // The call answers with the next region past an unmapped address.
    const bool inside = kr == KERN_SUCCESS && address >= start && address < start + size;
    if (object != MACH_PORT_NULL) {
        mach_port_deallocate(mach_task_self(), object);
    }
    if (!inside) {
        return "not mapped";
    }
    std::string text;
    const auto flag = [&](vm_prot_t bit, const char* name) {
        if ((info.protection & bit) != 0) {
            if (!text.empty()) {
                text += " ";
            }
            text += name;
        }
    };
    flag(VM_PROT_READ, "read");
    flag(VM_PROT_WRITE, "write");
    flag(VM_PROT_EXECUTE, "execute");
    return text.empty() ? "none" : text;
}

// The function the hook replaces, at the start of a read-write page: mov w0, #7, ret.
void writeFunction(uintptr_t page)
{
    auto* const words = reinterpret_cast<volatile uint32_t*>(page);
    words[0] = kMovW0Seven;
    words[1] = 0xd65f03c0u; // ret
    sys_icache_invalidate(reinterpret_cast<void*>(page), 8);
}

// A stand-in for a page of the plugin's text: 16 KiB mapped read-write, with the
// function the hook replaces written at its start, and read-execute from then on, never
// read-write-execute (arm64 macOS is write-xor-execute; installHook makes its writable
// private copies itself). The address, or 0 when the page could not be made. The test
// that asked for it unmaps it.
uintptr_t mapTextPage()
{
    void* const page =
        mmap(nullptr, kPageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (page == MAP_FAILED) {
        return 0;
    }
    writeFunction(reinterpret_cast<uintptr_t>(page));
    if (mprotect(page, kPageSize, PROT_READ | PROT_EXEC) != 0) {
        munmap(page, kPageSize);
        return 0;
    }
    return reinterpret_cast<uintptr_t>(page);
}

// Lowers what the page at `address` may ever be protected to, to read and write: from
// then on it can be made writable but never executable again. A maximum can only be
// lowered, so this cannot be undone.
void allowNoExecute(uintptr_t address)
{
    (void)mach_vm_protect(mach_task_self(), address, kPageSize, TRUE, VM_PROT_READ | VM_PROT_WRITE);
}

// Where the tests send installHook's log, emptied before a test starts.
const char* const kLogPath = "/tmp/aalto2mod_hooks_test.log";
void startLog()
{
    setenv("AALTO2MOD_LOG", kLogPath, 1);
    remove(kLogPath);
}

// What the log holds: empty when nothing was written, as then there is no file.
std::string logText()
{
    std::ifstream file(kLogPath, std::ios::binary);
    if (!file) {
        return {};
    }
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

} // namespace

TEST(encodeBranch_matches_the_arm64_encoding)
{
    // Apple's assembler and disassembler both give 0x14000000 | 0xB82C9 == 0x140B82C9
    // for a branch from 0x17665C to 0x457180.
    CHECK_EQ(
        encodeBranch(0x17665C, 0x457180), 0x140B82C9u
    ); // (0x457180 - 0x17665C) >> 2 == 0xB82C9
    CHECK_EQ(encodeBranch(0x457180, 0x457180), 0x14000000u);
}

TEST(encodeBranch_rejects_out_of_range_or_misaligned)
{
    bool threw = false;
    try {
        static_cast<void>(encodeBranch(0x1000, 0x1000 + (1u << 27)));
    }
    catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
    threw = false;
    try {
        static_cast<void>(encodeBranch(0x1000, 0x1002));
    }
    catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(encodeBranch_accepts_the_exact_range_boundaries)
{
    // The extremes the amended contract accepts, pinned against the assembler's words:
    // b . - 0x8000000 is 16000000, b . + 0x7fffffc is 15ffffff. The most negative offset
    // -2^25 words is accepted, one word further throws.
    const uintptr_t from = uintptr_t{1} << 40;
    CHECK_EQ(encodeBranch(from, from - (uintptr_t{1} << 27)), 0x16000000u);
    CHECK_EQ(encodeBranch(from, from + ((uintptr_t{1} << 27) - 4)), 0x15FFFFFFu);
    bool threw = false;
    try {
        static_cast<void>(encodeBranch(from, from - (uintptr_t{1} << 27) - 4));
    }
    catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);
}

TEST(installHook_patches_the_site_and_runs_the_stub)
{
    const uintptr_t pageAddress = mapTextPage();
    CHECK(pageAddress != uintptr_t{0});
    if (pageAddress == 0)
        return;
    const uintptr_t veneerAddress = pageAddress + 0x800;
    volatile uint32_t* const words = reinterpret_cast<volatile uint32_t*>(pageAddress);

    hooks_test_counter = 0;
    hooks_test_return_target = reinterpret_cast<void*>(&hooks_test_return_here);
    Cave cave{veneerAddress, pageAddress + kPageSize};
    const HookSpec spec{
        pageAddress, kMovW0Seven, reinterpret_cast<const void*>(&hooks_test_stub), "test"
    };

    CHECK(installHook(spec, cave));

    // The site is a branch now, the veneer literal holds the stub address.
    const uint32_t siteWord = words[0];
    CHECK_EQ(siteWord >> 26, 0x05u);
    const uint64_t veneerLiteral = *reinterpret_cast<volatile uint64_t*>(veneerAddress + 8);
    CHECK_EQ(veneerLiteral, reinterpret_cast<uint64_t>(&hooks_test_stub));
    // The page is read-execute again, as the kernel reports it, not writable.
    CHECK_EQ(protectionOf(pageAddress), std::string("read execute"));

    const int result = reinterpret_cast<int (*)()>(pageAddress)();
    CHECK_EQ(result, 7);
    CHECK_EQ(hooks_test_counter, 1u);
    CHECK_EQ(cave.next, veneerAddress + 16);

    munmap(reinterpret_cast<void*>(pageAddress), kPageSize);
}

TEST(installHook_skips_a_word_mismatch_without_touching_a_page_or_logging)
{
    const uintptr_t pageAddress = mapTextPage();
    CHECK(pageAddress != uintptr_t{0});
    if (pageAddress == 0)
        return;
    volatile uint32_t* const words = reinterpret_cast<volatile uint32_t*>(pageAddress);
    startLog();

    const uintptr_t veneerAddress = pageAddress + 0x800;
    Cave cave{veneerAddress, pageAddress + kPageSize};
    const HookSpec spec{pageAddress, 0xffffffffu, nullptr, "test-mismatch"};
    CHECK(!installHook(spec, cave));
    CHECK_EQ(words[0], kMovW0Seven);
    CHECK_EQ(cave.next, veneerAddress);
    // The caller's "skip test-mismatch" summary is written once, by mod_main.cpp;
    // installHook itself neither logs nor touches a page.
    CHECK_EQ(logText(), std::string(""));
    // Nothing was touched: the page is as it was mapped.
    CHECK_EQ(protectionOf(pageAddress), std::string("read execute"));

    munmap(reinterpret_cast<void*>(pageAddress), kPageSize);
}

// ---- A hook that cannot be installed
// ----------------------------------------------------------------
//
// Every page installHook made writable must be read-execute again when it returns false,
// or the host would fault on the next instruction it fetches there. The failures below
// are brought about by the pages themselves, not by a seam in the code: a veneer on a
// page that is not mapped, and pages whose maximum protection leaves out execute, so
// that they can be made writable but never executable again.

TEST(installHook_leaves_the_site_page_as_it_was_when_the_veneer_page_is_not_mapped)
{
    // Two pages, and the second given up again: a site page with no page mapped right
    // after it, near enough for a branch.
    void* const pages =
        mmap(nullptr, 2 * kPageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    CHECK(pages != MAP_FAILED);
    if (pages == MAP_FAILED)
        return;
    const uintptr_t pageAddress = reinterpret_cast<uintptr_t>(pages);
    const uintptr_t hole = pageAddress + kPageSize;
    CHECK_EQ(munmap(reinterpret_cast<void*>(hole), kPageSize), 0);
    writeFunction(pageAddress);
    CHECK_EQ(mprotect(pages, kPageSize, PROT_READ | PROT_EXEC), 0);
    volatile uint32_t* const words = reinterpret_cast<volatile uint32_t*>(pageAddress);
    // The precondition: the page after the site is not mapped.
    CHECK_EQ(protectionOf(hole), std::string("not mapped"));
    startLog();

    Cave cave{hole, hole + kPageSize};
    const HookSpec spec{
        pageAddress, kMovW0Seven, reinterpret_cast<const void*>(&hooks_test_stub), "test-no-veneer"
    };

    CHECK(!installHook(spec, cave));
    // The site still holds its word, on a page that is read-execute, and the cave did not move.
    CHECK_EQ(words[0], kMovW0Seven);
    CHECK_EQ(protectionOf(pageAddress), std::string("read execute"));
    CHECK_EQ(cave.next, hole);
    // KERN_INVALID_ADDRESS is 1.
    CHECK_EQ(
        logText(),
        std::string("installHook test-no-veneer: cannot make the veneer page writable, kr 1\n")
    );

    munmap(pages, 2 * kPageSize);
}

TEST(installHook_throws_before_it_touches_a_page_when_the_branch_cannot_be_encoded)
{
    // The ends of one reserved region, one gibibyte apart: both mapped, too far apart for
    // a branch. Encoding the branch throws, and that has to happen before any page is
    // made writable: thrown after, it would leave the site page writable with nothing
    // said.
    constexpr size_t kGap = size_t{1} << 30;
    void* const region = mmap(nullptr, kGap + kPageSize, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
    CHECK(region != MAP_FAILED);
    if (region == MAP_FAILED)
        return;
    const uintptr_t site = reinterpret_cast<uintptr_t>(region);
    const uintptr_t veneer = site + kGap;
    CHECK_EQ(mprotect(reinterpret_cast<void*>(site), kPageSize, PROT_READ | PROT_WRITE), 0);
    writeFunction(site);
    auto* const words = reinterpret_cast<volatile uint32_t*>(site);
    CHECK_EQ(mprotect(reinterpret_cast<void*>(site), kPageSize, PROT_READ | PROT_EXEC), 0);
    CHECK_EQ(mprotect(reinterpret_cast<void*>(veneer), kPageSize, PROT_READ | PROT_WRITE), 0);
    // The precondition: two mapped pages, a branch apart by more than a branch can reach.
    CHECK_EQ(protectionOf(site), std::string("read execute"));
    CHECK_EQ(protectionOf(veneer), std::string("read write"));

    startLog();
    Cave cave{veneer, veneer + kPageSize};
    const HookSpec spec{
        site, kMovW0Seven, reinterpret_cast<const void*>(&hooks_test_stub), "test-far"
    };
    bool threw = false;
    try {
        (void)installHook(spec, cave);
    }
    catch (const std::invalid_argument&) {
        threw = true;
    }
    CHECK(threw);

    // Nothing was touched: no page changed protection, no word was written, nothing was
    // logged, and the cave did not move.
    CHECK_EQ(protectionOf(site), std::string("read execute"));
    CHECK_EQ(protectionOf(veneer), std::string("read write"));
    CHECK_EQ(words[0], kMovW0Seven);
    CHECK_EQ(*reinterpret_cast<volatile uint64_t*>(veneer), uint64_t{0});
    CHECK_EQ(logText(), std::string(""));
    CHECK_EQ(cave.next, veneer);

    munmap(region, kGap + kPageSize);
}

TEST(installHook_makes_the_site_page_executable_again_when_the_veneer_page_cannot_be)
{
    // A veneer on a page of its own, one that can be made writable but never executable
    // again. The site page is the ordinary one, and it is still writable when the
    // veneer's restore fails.
    const uintptr_t sitePage = mapTextPage();
    const uintptr_t veneerPage = mapTextPage();
    CHECK(sitePage != uintptr_t{0});
    CHECK(veneerPage != uintptr_t{0});
    if (sitePage == 0 || veneerPage == 0)
        return;
    volatile uint32_t* const words = reinterpret_cast<volatile uint32_t*>(sitePage);
    const uintptr_t veneerAddress = veneerPage + 0x800;
    allowNoExecute(veneerPage);
    startLog();

    Cave cave{veneerAddress, veneerPage + kPageSize};
    const HookSpec spec{
        sitePage, kMovW0Seven, reinterpret_cast<const void*>(&hooks_test_stub), "test-no-exec"
    };
    CHECK(!installHook(spec, cave));

    // The original word is back, on a page that is executable again. The veneer page
    // could not be, which the log says; it holds no code of the plugin's.
    CHECK_EQ(words[0], kMovW0Seven);
    CHECK_EQ(protectionOf(sitePage), std::string("read execute"));
    // KERN_PROTECTION_FAILURE is 2.
    CHECK_EQ(
        logText(),
        std::string(
            "installHook test-no-exec: cannot restore the veneer page to read-execute, kr 2; "
            "site word written back, site page read-execute again; the veneer page is left "
            "read-write and not executable\n"
        )
    );
    CHECK_EQ(protectionOf(veneerPage), std::string("read write"));
    CHECK_EQ(cave.next, veneerAddress);

    munmap(reinterpret_cast<void*>(sitePage), kPageSize);
    munmap(reinterpret_cast<void*>(veneerPage), kPageSize);
}

TEST(installHook_says_so_when_the_site_page_cannot_be_made_executable_again)
{
    // A site page that can be made writable but never executable again: the one failure
    // that leaves code the host will fetch. The word goes back and the log says what is
    // wrong with the page. The veneer is on a page of its own, an ordinary one.
    const uintptr_t sitePage = mapTextPage();
    const uintptr_t veneerPage = mapTextPage();
    CHECK(sitePage != uintptr_t{0});
    CHECK(veneerPage != uintptr_t{0});
    if (sitePage == 0 || veneerPage == 0)
        return;
    volatile uint32_t* const words = reinterpret_cast<volatile uint32_t*>(sitePage);
    const uintptr_t veneerAddress = veneerPage + 0x800;
    allowNoExecute(sitePage);
    CHECK_EQ(mprotect(reinterpret_cast<void*>(sitePage), kPageSize, PROT_READ), 0);
    CHECK_EQ(protectionOf(sitePage), std::string("read"));
    startLog();

    Cave cave{veneerAddress, veneerPage + kPageSize};
    const HookSpec spec{
        sitePage, kMovW0Seven, reinterpret_cast<const void*>(&hooks_test_stub), "test-site-stuck"
    };
    CHECK(!installHook(spec, cave));

    // The original word is back. The page stays writable, which nothing can change, and
    // the veneer page is read-execute again.
    CHECK_EQ(words[0], kMovW0Seven);
    CHECK_EQ(protectionOf(sitePage), std::string("read write"));
    CHECK_EQ(protectionOf(veneerPage), std::string("read execute"));
    // KERN_PROTECTION_FAILURE is 2.
    CHECK_EQ(
        logText(),
        std::string(
            "installHook test-site-stuck: cannot restore the site page to read-execute, kr 2; "
            "site word written back, and the site page could not be made executable again "
            "either, kr 2: the site page is left read-write and its code cannot run\n"
        )
    );
    CHECK_EQ(cave.next, veneerAddress);

    munmap(reinterpret_cast<void*>(sitePage), kPageSize);
    munmap(reinterpret_cast<void*>(veneerPage), kPageSize);
}

TEST(installHook_refuses_a_veneer_that_would_run_past_the_cave)
{
    const uintptr_t pageAddress = mapTextPage();
    CHECK(pageAddress != uintptr_t{0});
    if (pageAddress == 0)
        return;
    volatile uint32_t* const words = reinterpret_cast<volatile uint32_t*>(pageAddress);
    const uintptr_t veneerAddress = pageAddress + 0x800;
    const uintptr_t veneerEnd = pageAddress + kPageSize;
    startLog();

    // Eight bytes of room are not enough for the 16-byte veneer, and a cave past its
    // end is refused too. Neither touches the site or the pages.
    for (const Cave& cave : {Cave{veneerAddress, veneerAddress + 8}, Cave{veneerEnd + 16, veneerEnd}}) {
        Cave copy = cave;
        const HookSpec spec{
            pageAddress, kMovW0Seven, reinterpret_cast<const void*>(&hooks_test_stub), "test-cave-full"
        };
        CHECK(!installHook(spec, copy));
        CHECK_EQ(copy.next, cave.next);
        CHECK_EQ(words[0], kMovW0Seven);
        CHECK_EQ(protectionOf(pageAddress), std::string("read execute"));
    }
    CHECK_EQ(
        logText(),
        std::string(
            "installHook test-cave-full: no room in the code cave for a veneer\n"
            "installHook test-cave-full: no room in the code cave for a veneer\n"
        )
    );

    // Exactly one veneer of room is enough.
    Cave exact{veneerAddress, veneerAddress + 16};
    const HookSpec spec{
        pageAddress, kMovW0Seven, reinterpret_cast<const void*>(&hooks_test_stub), "test-cave-exact"
    };
    CHECK(installHook(spec, exact));
    CHECK_EQ(exact.next, veneerAddress + 16);
    CHECK_EQ(protectionOf(pageAddress), std::string("read execute"));

    munmap(reinterpret_cast<void*>(pageAddress), kPageSize);
}

// ---- The probe of the page protection
// ----------------------------------------------------------------
//
// The load constructor runs this on the code cave before the first hook. The cave holds
// no code, so a failure there costs nothing, and it would be the same failure on a site
// page, where it would leave code that cannot be executed.

TEST(protectionChangesWork_leaves_a_text_page_as_it_was)
{
    const uintptr_t pageAddress = mapTextPage();
    CHECK(pageAddress != uintptr_t{0});
    if (pageAddress == 0)
        return;
    startLog();

    CHECK(protectionChangesWork(pageAddress + 0x800));
    // Writable, then executable again, and nothing else: the page's words are still
    // there and nothing was logged.
    CHECK_EQ(protectionOf(pageAddress), std::string("read execute"));
    CHECK_EQ(*reinterpret_cast<volatile uint32_t*>(pageAddress), kMovW0Seven);
    CHECK_EQ(logText(), std::string(""));

    munmap(reinterpret_cast<void*>(pageAddress), kPageSize);
}

TEST(protectionChangesWork_is_false_where_no_page_is_mapped)
{
    // A page, and the one after it given up again: an address known to be unmapped.
    void* const pages =
        mmap(nullptr, 2 * kPageSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    CHECK(pages != MAP_FAILED);
    if (pages == MAP_FAILED)
        return;
    const uintptr_t hole = reinterpret_cast<uintptr_t>(pages) + kPageSize;
    CHECK_EQ(munmap(reinterpret_cast<void*>(hole), kPageSize), 0);
    CHECK_EQ(protectionOf(hole), std::string("not mapped"));
    startLog();

    CHECK(!protectionChangesWork(hole));
    // KERN_INVALID_ADDRESS is 1.
    CHECK_EQ(
        logText(),
        std::string("the page protection cannot be changed: cannot make the page writable, kr 1\n")
    );

    munmap(pages, 2 * kPageSize);
}

TEST(protectionChangesWork_is_false_on_a_page_that_cannot_be_executable_again)
{
    const uintptr_t pageAddress = mapTextPage();
    CHECK(pageAddress != uintptr_t{0});
    if (pageAddress == 0)
        return;
    allowNoExecute(pageAddress);
    startLog();

    CHECK(!protectionChangesWork(pageAddress));
    // KERN_PROTECTION_FAILURE is 2.
    CHECK_EQ(
        logText(),
        std::string(
            "the page protection cannot be changed: cannot make the page executable again, "
            "kr 2; the page is left read-write and not executable\n"
        )
    );
    CHECK_EQ(protectionOf(pageAddress), std::string("read write"));

    munmap(reinterpret_cast<void*>(pageAddress), kPageSize);
}

TEST(pluginImageBase_is_zero_without_the_plugin_loaded)
{
    CHECK_EQ(pluginImageBase(), uintptr_t{0});
}
