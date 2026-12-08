#include "log.hpp"

#include <cstdio>
#include <cstdlib>
#include <mutex>

namespace aalto2mod {
namespace {

constexpr const char* kDefaultPath = "/tmp/aalto2mod.log";

// One writer at a time. std::mutex is constant-initialised, so this is ready before
// any dynamic initialiser, including the dylib's load constructor.
std::mutex g_logMutex;

// Read for every line, so that a test can redirect the log while the process runs.
const char* logPath()
{
    const char* path = std::getenv("AALTO2MOD_LOG");
    return (path != nullptr && path[0] != '\0') ? path : kDefaultPath;
}

} // namespace

void logLine(const std::string& line) noexcept
{
    try {
        std::lock_guard<std::mutex> lock(g_logMutex);
        // Write errors are not reported: a failure to log must never reach the host.
        if (FILE* file = std::fopen(logPath(), "a")) {
            std::fwrite(line.data(), 1, line.size(), file);
            std::fputc('\n', file);
            std::fclose(file);
        }
    }
    catch (...) {
        // Only taking the mutex could throw. Dropping the line beats terminating the host.
    }
}

} // namespace aalto2mod
