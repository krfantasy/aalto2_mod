#include "hooks.hpp"
#include "log.hpp"
#include "params.hpp"

#include "aalto_build.hpp"

#include <cstdint>
#include <string>
#include <unistd.h>

// The stub of the params hook and the resume address it loads, C linkage so the
// assembly references the plain names. mod_main.cpp fills the global in before the
// hook is installed: the plugin's load address is random per run and must not be
// baked into the stub as movz/movk immediates.
extern "C" {
uint64_t g_aalto2mod_params_resume = 0;
void aalto2mod_stub_ctor();
}

namespace {

// The one code cave, started at the executable tail of the plugin (b203::kCaveAddr)
// once the plugin image is found. Every hook this dylib installs takes the next 16
// bytes of it; installHook advances it only after a successful install.
aalto2mod::Cave g_cave{0};

// The params hook is the foundation of the mod: without it the three parameters do
// not exist and running the stock constructor is the safe state. The hooks of the
// later tasks install only when paramsHookInstalled() is true.
bool g_paramsInstalled = false;

}  // namespace

namespace aalto2mod {

// True when the params hook installed, so osc/fm, osc/am and osc/timbre_mod exist
// and later hooks can address them.
bool paramsHookInstalled() {
  return g_paramsInstalled;
}

}  // namespace aalto2mod

// Runs when the dylib is loaded. A patched bundle therefore installs its hooks as
// soon as it is opened by any host, before the first plugin instance is built.
__attribute__((constructor)) void onLoad() {
  aalto2mod::logLine("aalto2mod loaded into pid " + std::to_string(::getpid()));

  const uintptr_t base = aalto2mod::pluginImageBase();
  if (base == 0) {
    aalto2mod::logLine("skip params: the plugin image is not loaded");
    return;
  }
  g_cave.next = base + aalto2mod::b203::kCaveAddr;
  g_aalto2mod_params_resume = base + aalto2mod::b203::kReturnParams;

  const aalto2mod::HookSpec spec{base + aalto2mod::b203::kSiteParams,
                                 aalto2mod::b203::kWordParams,
                                 reinterpret_cast<const void*>(&aalto2mod_stub_ctor),
                                 "params"};
  g_paramsInstalled = aalto2mod::installHook(spec, g_cave);
  // installHook logs the detail of a failure itself ("skip params" on a word
  // mismatch, the mach_vm_protect error otherwise); this line is the one answer to
  // "did it install?".
  aalto2mod::logLine(g_paramsInstalled ? "installed params" : "skip params");
}
