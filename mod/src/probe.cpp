#include "probe.hpp"

#include "aalto_build.hpp"
#include "log.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>

#include <fcntl.h>
#include <unistd.h>

namespace aalto2mod::probe {

namespace {

// Everything below is set once by init() on the loading thread and only read on the
// audio thread afterwards.
bool g_enabled = false;
std::string g_dir;      // AALTO2MOD_PROBE_DIR
uint64_t g_callsLo = 1; // AALTO2MOD_PROBE_CALLS, inclusive
uint64_t g_callsHi = 6;
bool g_coreOn[kCoreBufferCount] = {}; // AALTO2MOD_PROBE_BUFFERS
bool g_rowOn[kRowCount] = {};

constexpr const char* kCoreNames[kCoreBufferCount] = {
    "carrier", "mod", "in1", "in2", "in3", "in4", "in5", "in6", "in7", "in8", "in9",
};
constexpr const char* kRowNames[kRowCount] = {
    "row0", "row1", "row2", "row3", "row4", "row5", "row6", "row7",
};

// The number of the core call now running: it counts every processCore invocation
// from the first. Four voices are processed per 64-frame host block and each voice's
// oscillator calls processCore twice (the two half-blocks), so a host block is eight
// calls and the voice dumps carry every second number: voice 1, core 1, core 2,
// voice 3, core 3, core 4, …
//
// The count starts at 1 with the first call the plugin makes, not with the first call
// that sees a note: a hook cannot see note events. In the offline harness calls 1..8
// belong to the discarded warm-up block, whose oscillators run too, with the default
// knob values; the note phase starts at call 9.
//
// The counter is atomic only so that an enabled probe does not data-race when a host
// renders instances on parallel threads; no other state is published through it, so
// relaxed ordering is enough. Numbering stays exact for the single-threaded harness:
// dumpCore takes n=1, 2, ... in order and dumpVoice reads n=current+1. Under
// concurrent instances the numbers are best-effort diagnostic labels, not a coherent
// trace across instances.
std::atomic<uint64_t> g_callCount{0};

// One enable flag per name, for parsing AALTO2MOD_PROBE_BUFFERS.
bool* flagFor(const char* name)
{
    for (size_t i = 0; i < kCoreBufferCount; ++i) {
        if (std::strcmp(name, kCoreNames[i]) == 0) {
            return &g_coreOn[i];
        }
    }
    for (size_t i = 0; i < kRowCount; ++i) {
        if (std::strcmp(name, kRowNames[i]) == 0) {
            return &g_rowOn[i];
        }
    }
    return nullptr;
}

// Strict "lo:hi" parser for AALTO2MOD_PROBE_CALLS: decimal digits only, exactly one
// colon, no sign, whitespace or trailing text, no overflow, and 1 <= lo <= hi.
// Leaves lo and hi untouched on failure.
bool parseCalls(const char* text, uint64_t& lo, uint64_t& hi)
{
    constexpr uint64_t kMax = std::numeric_limits<uint64_t>::max();
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    const auto number = [&](const char*& p, uint64_t& value) {
        if (!digit(*p)) {
            return false;
        }
        value = 0;
        while (digit(*p)) {
            const uint64_t d = static_cast<uint64_t>(*p - '0');
            if (value > (kMax - d) / 10) {
                return false; // overflow
            }
            value = value * 10 + d;
            ++p;
        }
        return true;
    };
    const char* p = text;
    uint64_t first = 0;
    uint64_t second = 0;
    if (!number(p, first) || *p != ':') {
        return false;
    }
    ++p;
    if (!number(p, second) || *p != '\0' || first < 1 || first > second) {
        return false;
    }
    lo = first;
    hi = second;
    return true;
}

// Writes `bytes` of `data` to `fd`, looping over partial writes. False on any error.
bool writeAll(int fd, const void* data, size_t bytes)
{
    const char* p = static_cast<const char*>(data);
    while (bytes > 0) {
        const ssize_t written = ::write(fd, p, bytes);
        if (written <= 0) {
            return false;
        }
        p += written;
        bytes -= static_cast<size_t>(written);
    }
    return true;
}

// Creates/truncates <dir>/<kind>_<n>_<name>.f32 and writes 64 little-endian float32
// from `data`. kind is "voice" for the input rows and "core" for the call buffers.
void dumpF32(const char* kind, const char* name, uint64_t n, const float* data)
{
    char path[1024];
    const int pathLength = std::snprintf(
        path, sizeof path, "%s/%s_%llu_%s.f32", g_dir.c_str(), kind,
        static_cast<unsigned long long>(n), name
    );
    if (pathLength < 0 || static_cast<size_t>(pathLength) >= sizeof path) {
        return; // failed or truncated path: skip the dump, never write elsewhere
    }
    const int fd = ::open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        return;
    }
    writeAll(fd, data, kFrameSize * sizeof(float));
    ::close(fd);
}

// Appends one line to <dir>/index_param.txt: "<tag> <n> <index>".
void appendIndexLine(const char* tag, uint64_t n, float index)
{
    char path[1024];
    const int pathLength =
        std::snprintf(path, sizeof path, "%s/index_param.txt", g_dir.c_str());
    if (pathLength < 0 || static_cast<size_t>(pathLength) >= sizeof path) {
        return;
    }
    char line[64];
    const int length = std::snprintf(
        line, sizeof line, "%s %llu %.9g\n", tag, static_cast<unsigned long long>(n),
        static_cast<double>(index)
    );
    if (length <= 0 || static_cast<size_t>(length) >= sizeof line) {
        return;
    }
    const int fd = ::open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd < 0) {
        return;
    }
    writeAll(fd, line, static_cast<size_t>(length));
    ::close(fd);
}

} // namespace

void init()
{
    const char* dir = std::getenv("AALTO2MOD_PROBE_DIR");
    if (dir == nullptr || dir[0] == '\0') {
        return; // off by default: the hooks do no I/O at all
    }
    g_dir = dir;
    g_enabled = true;

    g_callsLo = 1;
    g_callsHi = 6;
    if (const char* calls = std::getenv("AALTO2MOD_PROBE_CALLS")) {
        uint64_t lo = 0;
        uint64_t hi = 0;
        if (parseCalls(calls, lo, hi)) {
            g_callsLo = lo;
            g_callsHi = hi;
        }
        else {
            logLine(std::string("probe: invalid AALTO2MOD_PROBE_CALLS '") + calls
                    + "'; expected lo:hi with 1 <= lo <= hi; using default 1:6");
        }
    }

    // Every buffer on unless the variable names a subset of them.
    const char* buffers = std::getenv("AALTO2MOD_PROBE_BUFFERS");
    const bool all = buffers == nullptr || std::strcmp(buffers, "all") == 0;
    for (bool& on : g_coreOn) {
        on = all;
    }
    for (bool& on : g_rowOn) {
        on = all;
    }
    if (buffers != nullptr && !all) {
        const char* p = buffers;
        for (;;) {
            const char* comma = std::strchr(p, ',');
            const size_t length =
                comma != nullptr ? static_cast<size_t>(comma - p) : std::strlen(p);
            if (length == 0) {
                // Covers an empty value, a leading comma and a trailing comma.
                logLine("probe: ignoring empty buffer name in AALTO2MOD_PROBE_BUFFERS");
            }
            else {
                char name[16];
                bool known = false;
                if (length < sizeof name) {
                    std::memcpy(name, p, length);
                    name[length] = '\0';
                    if (bool* flag = flagFor(name)) {
                        *flag = true;
                        known = true;
                    }
                }
                if (!known) {
                    logLine(std::string("probe: ignoring unknown buffer name '")
                            + std::string(p, length) + "' in AALTO2MOD_PROBE_BUFFERS");
                }
            }
            if (comma == nullptr) {
                break;
            }
            p = comma + 1;
        }
    }
}

bool enabled()
{
    return g_enabled;
}

void dumpVoice(const void* rows, float index)
{
    if (!g_enabled) {
        return;
    }
    const uint64_t n = g_callCount.load(std::memory_order_relaxed) + 1; // first core call
    if (n >= g_callsLo && n <= g_callsHi) {
        const auto* base = static_cast<const unsigned char*>(rows);
        for (size_t k = 0; k < kRowCount; ++k) {
            if (g_rowOn[k]) {
                dumpF32(
                    "voice", kRowNames[k], n,
                    reinterpret_cast<const float*>(base + k * b203::kVoiceRowStride)
                );
            }
        }
    }
    appendIndexLine("voice", n, index);
}

void dumpCore(const void* frameSp, const float* carrier, const float* mod, float index)
{
    if (!g_enabled) {
        return;
    }
    const uint64_t n = g_callCount.fetch_add(1, std::memory_order_relaxed) + 1;
    const bool inRange = n >= g_callsLo && n <= g_callsHi;
    if (inRange) {
        const auto* sp = static_cast<const unsigned char*>(frameSp);
        // in1..in6, in8, in9 lie at their fixed offsets from sp; in7 arrives as the
        // argument (it is the anchor of that layout in the hook call).
        static constexpr uint32_t kInOffsets[kCoreBufferCount - 2] = {
            b203::kOscFrameIn1, b203::kOscFrameIn2, b203::kOscFrameIn3,
            b203::kOscFrameIn4, b203::kOscFrameIn5, b203::kOscFrameIn6,
            b203::kOscFrameIn7, b203::kOscFrameIn8, b203::kOscFrameIn9,
        };
        const float* buffers[kCoreBufferCount] = {};
        buffers[0] = carrier;
        buffers[1] = mod;
        for (size_t i = 0; i < 9; ++i) {
            buffers[2 + i] = reinterpret_cast<const float*>(sp + kInOffsets[i]);
        }
        for (size_t i = 0; i < kCoreBufferCount; ++i) {
            if (g_coreOn[i]) {
                dumpF32("core", kCoreNames[i], n, buffers[i]);
            }
        }
    }
    appendIndexLine("core", n, index);
}

} // namespace aalto2mod::probe
