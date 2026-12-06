#include "log.hpp"

#include <string>
#include <unistd.h>

namespace {

// Runs when the dylib is loaded. A patched bundle therefore leaves this line in the
// log as soon as it is opened by any host.
__attribute__((constructor)) void onLoad() {
  aalto2mod::logLine("aalto2mod loaded into pid " + std::to_string(::getpid()));
}

}  // namespace
