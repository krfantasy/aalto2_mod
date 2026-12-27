#include "hooks.hpp"

#include "aalto_build.hpp"
#include "log.hpp"

#include <libkern/OSCacheControl.h>
#include <mach-o/dyld.h>
#include <mach-o/loader.h>
#include <mach/mach.h>
#include <mach/mach_vm.h>

#include <atomic>
#include <cstring>
#include <stdexcept>
#include <string>

namespace aalto2mod {
namespace {

constexpr mach_vm_size_t kPageSize = 16384; // arm64 macOS pages on this machine
constexpr uintptr_t kVeneerBytes = 16;
constexpr uintptr_t kBranchBytes = 4;

// The veneer: load the stub address from the literal that follows, then jump to it.
constexpr uint32_t kLdrX16Literal8 = 0x58000050; // ldr x16, #8
constexpr uint32_t kBrX16 = 0xd61f0200;          // br x16

// arm64 macOS is write-xor-execute: mach_vm_protect refuses a page that is writable
// and executable at once. VM_PROT_COPY makes a private copy of the page that can be
// written without execute permission; read-execute is restored afterwards.
kern_return_t makeWritable(mach_vm_address_t page)
{
    return mach_vm_protect(
        mach_task_self(), page, kPageSize, FALSE, VM_PROT_READ | VM_PROT_WRITE | VM_PROT_COPY
    );
}

kern_return_t makeExecutable(mach_vm_address_t page)
{
    return mach_vm_protect(
        mach_task_self(), page, kPageSize, FALSE, VM_PROT_READ | VM_PROT_EXECUTE
    );
}

mach_vm_address_t pageOf(uintptr_t address)
{
    return static_cast<mach_vm_address_t>(address) & ~(kPageSize - 1);
}

// True when the LC_LOAD_DYLIB command, of `cmdsize` bytes, names a dylib whose install
// name ends in `suffix`. Every read is bounded by the command's own size: the Mach-O
// header and its command list are image data, so a malformed command is refused rather
// than read past.
bool namesDylibEndingIn(const load_command* command, uint32_t cmdsize, const char* suffix)
{
    if (cmdsize < sizeof(dylib_command)) {
        return false;
    }
    const auto* dylib = reinterpret_cast<const dylib_command*>(command);
    const uint32_t nameOffset = dylib->dylib.name.offset;
    if (nameOffset < sizeof(dylib_command) || nameOffset >= cmdsize) {
        return false;
    }
    const char* const name = reinterpret_cast<const char*>(command) + nameOffset;
    const size_t maxLength = static_cast<size_t>(cmdsize) - nameOffset;
    const void* const terminator = std::memchr(name, '\0', maxLength);
    if (terminator == nullptr) {
        return false;
    }
    const size_t nameLength = static_cast<const char*>(terminator) - name;
    const size_t suffixLength = std::strlen(suffix);
    return nameLength >= suffixLength &&
           std::memcmp(name + nameLength - suffixLength, suffix, suffixLength) == 0;
}

// The first loaded Mach-O 64 image that carries the 2.0.3 arm64 UUID and depends on
// libaalto2mod.dylib, else the first image with that UUID, else 0.
uintptr_t findPluginImageBase()
{
    constexpr const char* kModDylibName = "libaalto2mod.dylib";
    uintptr_t firstUuidMatch = 0;
    const uint32_t imageCount = _dyld_image_count();
    for (uint32_t i = 0; i < imageCount; ++i) {
        const auto* header = reinterpret_cast<const mach_header_64*>(_dyld_get_image_header(i));
        if (header == nullptr || header->magic != MH_MAGIC_64) {
            continue;
        }
        bool uuidMatches = false;
        bool dependsOnMod = false;
        const char* const commands = reinterpret_cast<const char*>(header + 1);
        const size_t commandsSize = static_cast<size_t>(header->sizeofcmds);
        const char* cursor = commands;
        for (uint32_t cmd = 0; cmd < header->ncmds; ++cmd) {
            if (static_cast<size_t>(cursor - commands) > commandsSize ||
                commandsSize - static_cast<size_t>(cursor - commands) < sizeof(load_command)) {
                break; // truncated or malformed commands; stop reading this image
            }
            const auto* command = reinterpret_cast<const load_command*>(cursor);
            const uint32_t cmdsize = command->cmdsize;
            if (cmdsize < sizeof(load_command) ||
                cmdsize > commandsSize - static_cast<size_t>(cursor - commands)) {
                break; // malformed commands; stop reading this image
            }
            if (command->cmd == LC_UUID) {
                if (cmdsize >= sizeof(uuid_command)) {
                    const auto* uuid = reinterpret_cast<const uuid_command*>(command);
                    uuidMatches =
                        std::memcmp(uuid->uuid, b203::kArm64Uuid, sizeof b203::kArm64Uuid) == 0;
                }
            }
            else if (command->cmd == LC_LOAD_DYLIB &&
                     namesDylibEndingIn(command, cmdsize, kModDylibName)) {
                dependsOnMod = true;
            }
            cursor += cmdsize;
        }
        if (uuidMatches) {
            if (dependsOnMod) {
                return reinterpret_cast<uintptr_t>(header);
            }
            if (firstUuidMatch == 0) {
                firstUuidMatch = reinterpret_cast<uintptr_t>(header);
            }
        }
    }
    return firstUuidMatch;
}

} // namespace

uint32_t encodeBranch(uintptr_t from, uintptr_t to)
{
    if (from % 4 != 0 || to % 4 != 0) {
        throw std::invalid_argument("encodeBranch: addresses must be multiples of 4");
    }
    // The distance, in 64 bits because the addresses are 64-bit, must fit the 26-bit
    // signed offset in words: -128 MiB through +128 MiB minus one instruction.
    const int64_t delta = static_cast<int64_t>(to) - static_cast<int64_t>(from);
    if (delta < -(1LL << 27) || delta > (1LL << 27) - 4) {
        throw std::invalid_argument("encodeBranch: branch distance of 128 MiB or more");
    }
    return 0x14000000u | (static_cast<uint32_t>(delta / 4) & 0x3ffffffu);
}

bool protectionChangesWork(uintptr_t address)
{
    const mach_vm_address_t page = pageOf(address);
    kern_return_t kr = makeWritable(page);
    if (kr != KERN_SUCCESS) {
        logLine(
            "the page protection cannot be changed: cannot make the page writable, kr " +
            std::to_string(kr)
        );
        return false;
    }
    kr = makeExecutable(page);
    if (kr != KERN_SUCCESS) {
        logLine(
            "the page protection cannot be changed: cannot make the page executable again, kr " +
            std::to_string(kr) + "; the page is left read-write and not executable"
        );
        return false;
    }
    return true;
}

bool installHook(const HookSpec& spec, Cave& cave)
{
    volatile uint32_t* const site = reinterpret_cast<volatile uint32_t*>(spec.site);
    volatile uint32_t* const veneer = reinterpret_cast<volatile uint32_t*>(cave.next);
    void* const siteMemory = reinterpret_cast<void*>(spec.site);
    void* const veneerMemory = reinterpret_cast<void*>(cave.next);

    // 1. The word check runs first, so that a wrong build is left completely untouched.
    //    The caller logs the "skip" summary for a false result.
    if (*site != spec.expectedWord) {
        return false;
    }

    // 2. A cave with no room for another veneer is refused before any page is touched.
    if (cave.end < cave.next || cave.end - cave.next < kVeneerBytes) {
        logLine(
            std::string("installHook ") + spec.name +
            ": no room in the code cave for a veneer"
        );
        return false;
    }

    // 3. The branch word, before any page is touched. Encoding it can throw, and a
    //    throw after a page was made writable would leave that page writable, with
    //    nothing said.
    const uint32_t branch = encodeBranch(spec.site, cave.next);

    // 4. Writable private copies of the two pages, one call when they share a page. The
    //    veneer page is made writable first and the site page last, so that if any later
    //    step fails, the site page is the one still writable and the original word can
    //    be written back.
    const mach_vm_address_t sitePage = pageOf(spec.site);
    const mach_vm_address_t veneerPage = pageOf(cave.next);
    const bool samePage = sitePage == veneerPage;
    kern_return_t kr = KERN_SUCCESS;
    if (!samePage) {
        kr = makeWritable(veneerPage);
        if (kr != KERN_SUCCESS) {
            logLine(
                std::string("installHook ") + spec.name +
                ": cannot make the veneer page writable, kr " + std::to_string(kr)
            );
            return false;
        }
    }
    kr = makeWritable(sitePage);
    if (kr != KERN_SUCCESS) {
        if (!samePage) {
            // Undo what was done, and say how that went: a veneer page left writable holds
            // code that cannot run.
            const kern_return_t undone = makeExecutable(veneerPage);
            logLine(
                std::string("installHook ") + spec.name +
                ": cannot make the site page writable, kr " + std::to_string(kr) +
                (undone == KERN_SUCCESS
                     ? "; the veneer page is read-execute again"
                     : "; and the veneer page could not be made executable again, kr " +
                           std::to_string(undone) +
                           ": the veneer page is left read-write and the code on it cannot run")
            );
        }
        else {
            logLine(
                std::string("installHook ") + spec.name +
                ": cannot make the site page writable, kr " + std::to_string(kr)
            );
        }
        return false;
    }

    // 5. Write the veneer and the branch, then flush the instruction cache over both.
    veneer[0] = kLdrX16Literal8;
    veneer[1] = kBrX16;
    *reinterpret_cast<volatile uint64_t*>(veneer + 2) = reinterpret_cast<uintptr_t>(spec.stub);
    *site = branch;
    sys_icache_invalidate(veneerMemory, kVeneerBytes);
    sys_icache_invalidate(siteMemory, kBranchBytes);

    // 6. Restore read-execute. The site page is restored last, so when a restore fails
    //    the site page is the one still writable and the original word can be written
    //    back into it. It is made executable again whatever failed: code around the site
    //    has to keep running, whether or not the veneer could be made executable.
    const auto restoreFailed = [&](const char* which, kern_return_t code) {
        *site = spec.expectedWord;
        sys_icache_invalidate(siteMemory, kBranchBytes);
        std::string line = std::string("installHook ") + spec.name + ": cannot restore the " +
                           which + " page to read-execute, kr " + std::to_string(code) +
                           "; site word written back";
        const kern_return_t siteAgain = makeExecutable(sitePage);
        if (siteAgain == KERN_SUCCESS) {
            line += ", site page read-execute again";
        }
        else {
            // Nothing more can be done for this page: the host will fault on the first
            // instruction it fetches from it.
            line += ", and the site page could not be made executable again either, kr " +
                    std::to_string(siteAgain) +
                    ": the site page is left read-write and its code cannot run";
        }
        if (std::strcmp(which, "veneer") == 0) {
            line += "; the veneer page is left read-write and not executable";
        }
        logLine(line);
    };
    if (!samePage) {
        kr = makeExecutable(veneerPage);
        if (kr != KERN_SUCCESS) {
            restoreFailed("veneer", kr);
            return false;
        }
    }
    kr = makeExecutable(sitePage);
    if (kr != KERN_SUCCESS) {
        restoreFailed("site", kr);
        return false;
    }

    // 7. Only a fully installed hook consumes a veneer slot.
    cave.next += kVeneerBytes;
    return true;
}

uintptr_t pluginImageBase()
{
    // Called at library load and from the constructors that need the unslid base. A
    // found base is kept; a zero is not cached, so a call made before the plugin is
    // loaded does not hide it for the rest of the process. The successful walk runs
    // once, before any audio thread can call this.
    static std::atomic<uintptr_t> cached{0};
    uintptr_t base = cached.load(std::memory_order_acquire);
    if (base != 0) {
        return base;
    }
    base = findPluginImageBase();
    if (base != 0) {
        cached.store(base, std::memory_order_release);
    }
    return base;
}

} // namespace aalto2mod
