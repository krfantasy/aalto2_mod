#pragma once

#include <functional>
#include <string>

namespace aalto2mod {

// Where the log lines of a module go: logLine in the plugin, a vector in the unit tests.
using LogSink = std::function<void(const std::string&)>;

// Appends `line` and a newline to the file named by the environment variable
// AALTO2MOD_LOG, or to /tmp/aalto2mod.log when that variable is unset or empty.
// The file is opened for every call, so lines survive a crashing host.
//
// Never throws: when anything fails, the line is dropped and the host notices nothing.
// Never call it from the audio thread: it takes a mutex and does file I/O.
void logLine(const std::string& line) noexcept;

} // namespace aalto2mod
