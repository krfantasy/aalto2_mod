#include "hooks.hpp"
#include "log.hpp"
#include "ml_types.hpp"
#include "move_list.hpp"
#include "osc_state.hpp"
#include "params.hpp"
#include "probe.hpp"
#include "ui.hpp"

#include "aalto_build.hpp"

#include <cstdint>
#include <string>
#include <unistd.h>

// The stubs of the eight hooks and the resume addresses they load, C linkage so
// the assembly references the plain names. mod_main.cpp fills each global in
// before its hook is installed: the plugin's load address is random per run and
// must not be baked into the stubs as movz/movk immediates.
extern "C" {
uint64_t g_aalto2mod_params_resume = 0;
uint64_t g_aalto2mod_voice_resume = 0;
uint64_t g_aalto2mod_after_core_resume = 0;
uint64_t g_aalto2mod_core_timbre_resume = 0;
uint64_t g_aalto2mod_timbre_meter_resume = 0;
uint64_t g_aalto2mod_am_meter_resume = 0;
uint64_t g_aalto2mod_osc_ui_resume = 0;
uint64_t g_aalto2mod_move_list_resume = 0;
void aalto2mod_stub_ctor();
void aalto2mod_stub_voice();
void aalto2mod_stub_after_core();
void aalto2mod_stub_core_timbre();
void aalto2mod_stub_timbre_meter();
void aalto2mod_stub_am_meter();
void aalto2mod_stub_osc_ui();
void aalto2mod_stub_move_list();
}

namespace {

// The one code cave, started at the executable tail of the plugin (b203::kCaveAddr)
// once the plugin image is found, and ending at kCaveEnd. Every hook this dylib
// installs takes the next 16 bytes of it; installHook advances it only after a
// successful install and refuses one that would run past the end.
aalto2mod::Cave g_cave{0, 0};

// The params hook is the foundation of the mod: without it the three parameters do
// not exist and running the stock constructor is the safe state. The hooks of the
// routes, of the timbre dial's display and of the panel install only when
// paramsHookInstalled() is true.
bool g_paramsInstalled = false;

// Installs the hooks, in the order that keeps every partial set safe: the parameters
// without the routes, the FM gate without AM and timbre, or the timbre route without
// its display, leave the plugin running as the vendor's does, or with less than the
// mod adds. onLoad below runs it and lets nothing it throws out.
void installHooks()
{
    aalto2mod::logLine("aalto2mod loaded into pid " + std::to_string(::getpid()));

    const uintptr_t base = aalto2mod::pluginImageBase();
    if (base == 0) {
        aalto2mod::logLine("skip params: the plugin image is not loaded");
        return;
    }
    g_cave.next = base + aalto2mod::b203::kCaveAddr;
    g_cave.end = base + aalto2mod::b203::kCaveEnd;
    static_assert(aalto2mod::b203::kCaveEnd > aalto2mod::b203::kCaveAddr);

    // The cave holds no code yet, so this is where to find out whether the two protection
    // changes a hook needs can be made at all. A failure here costs nothing, and it would
    // be the same failure on a site page, where it would leave code that cannot be
    // executed. The probe's own log line, written just before this one, says which
    // change failed and how.
    if (!aalto2mod::protectionChangesWork(g_cave.next)) {
        aalto2mod::logLine(
            "skip params, voice, after-core, timbre, timbre-meter, am-meter, osc-ui and move-list: "
            "nothing is installed"
        );
        return;
    }

    g_aalto2mod_params_resume = base + aalto2mod::b203::kReturnParams;

    const aalto2mod::HookSpec spec{
        base + aalto2mod::b203::kSiteParams, aalto2mod::b203::kWordParams,
        reinterpret_cast<const void*>(&aalto2mod_stub_ctor), "params"
    };
    g_paramsInstalled = aalto2mod::installHook(spec, g_cave);
    // installHook logs the detail of a protection or cave failure itself; a word
    // mismatch is silent there. This line is the one answer to "did it install?", and
    // the one "skip <name>" line a skipped hook writes.
    aalto2mod::logLine(g_paramsInstalled ? "installed params" : "skip params");

    // The plugin-call table initialises itself on first use: do that here, on the
    // loading thread, so the audio thread never sees the initialisation.
    (void)aalto2mod::ml::pluginApi();
    // The same for the stale window of the oscillator state table, in ticks of
    // mach_absolute_time(): it is computed here, once, and the audio thread only reads
    // the stored window.
    aalto2mod::initStaleWindow();
    // The probe's environment variables, read once; when the directory is unset the
    // audio hooks do no I/O at all.
    aalto2mod::probe::init();
    // The same for the GUI probe: its widget dump stays off unless asked for.
    aalto2mod::readUiProbeFlag();

    // The later hooks install only on top of the params hook: without the parameters
    // they would read, the stock behavior is the safe state. That goes for the two GUI
    // hooks too: what belongs on the panel are the toggles of the three parameters, and
    // in the popups' list are the parameters themselves.
    if (g_paramsInstalled) {
        g_aalto2mod_voice_resume = base + aalto2mod::b203::kReturnVoice;
        const aalto2mod::HookSpec voice{
            base + aalto2mod::b203::kSiteVoice, aalto2mod::b203::kWordVoice,
            reinterpret_cast<const void*>(&aalto2mod_stub_voice), "voice"
        };
        const bool voiceInstalled = aalto2mod::installHook(voice, g_cave);
        aalto2mod::logLine(voiceInstalled ? "installed voice" : "skip voice");

        g_aalto2mod_after_core_resume = base + aalto2mod::b203::kReturnAfterCore;
        const aalto2mod::HookSpec afterCore{
            base + aalto2mod::b203::kSiteAfterCore, aalto2mod::b203::kWordAfterCore,
            reinterpret_cast<const void*>(&aalto2mod_stub_after_core), "after-core"
        };
        const bool afterCoreInstalled = aalto2mod::installHook(afterCore, g_cave);
        aalto2mod::logLine(afterCoreInstalled ? "installed after-core" : "skip after-core");

        g_aalto2mod_core_timbre_resume = base + aalto2mod::b203::kReturnCoreTimbre;
        const aalto2mod::HookSpec coreTimbre{
            base + aalto2mod::b203::kSiteCoreTimbre, aalto2mod::b203::kWordCoreTimbre,
            reinterpret_cast<const void*>(&aalto2mod_stub_core_timbre), "timbre"
        };
        const bool timbreInstalled = aalto2mod::installHook(coreTimbre, g_cave);
        aalto2mod::logLine(timbreInstalled ? "installed timbre" : "skip timbre");

        // The display of the timbre route. It stores the pair the core-timbre hook measures,
        // and without that hook no pair is ever waiting, so the two may be installed in
        // either order and each on its own.
        g_aalto2mod_timbre_meter_resume = base + aalto2mod::b203::kReturnTimbreMeter;
        const aalto2mod::HookSpec timbreMeter{
            base + aalto2mod::b203::kSiteTimbreMeter, aalto2mod::b203::kWordTimbreMeter,
            reinterpret_cast<const void*>(&aalto2mod_stub_timbre_meter), "timbre-meter"
        };
        const bool meterInstalled = aalto2mod::installHook(timbreMeter, g_cave);
        aalto2mod::logLine(meterInstalled ? "installed timbre-meter" : "skip timbre-meter");

        // The display of the AM route on the carrier's amplitude dial. It reads the pair
        // the after-core hook folds and consumes it; without that hook no pair is ever
        // waiting, so the two may be installed in either order and each on its own.
        g_aalto2mod_am_meter_resume = base + aalto2mod::b203::kReturnAmMeter;
        const aalto2mod::HookSpec amMeter{
            base + aalto2mod::b203::kSiteAmMeter, aalto2mod::b203::kWordAmMeter,
            reinterpret_cast<const void*>(&aalto2mod_stub_am_meter), "am-meter"
        };
        const bool amMeterInstalled = aalto2mod::installHook(amMeter, g_cave);
        aalto2mod::logLine(amMeterInstalled ? "installed am-meter" : "skip am-meter");

        g_aalto2mod_osc_ui_resume = base + aalto2mod::b203::kReturnOscUi;
        const aalto2mod::HookSpec oscUi{
            base + aalto2mod::b203::kSiteOscUi, aalto2mod::b203::kWordOscUi,
            reinterpret_cast<const void*>(&aalto2mod_stub_osc_ui), "osc-ui"
        };
        const bool oscUiInstalled = aalto2mod::installHook(oscUi, g_cave);
        aalto2mod::logLine(oscUiInstalled ? "installed osc-ui" : "skip osc-ui");

        // The popups' arrows. The list it adds the three parameters to is the plugin's
        // own, and an entry whose parameter has no widget to open a popup of is stepped
        // over (findAdjacentEligibleParam, 0x1582cc), so this hook stands on its own.
        g_aalto2mod_move_list_resume = base + aalto2mod::b203::kReturnMoveList;
        const aalto2mod::HookSpec moveList{
            base + aalto2mod::b203::kSiteMoveList, aalto2mod::b203::kWordMoveList,
            reinterpret_cast<const void*>(&aalto2mod_stub_move_list), "move-list"
        };
        const bool moveListInstalled = aalto2mod::installHook(moveList, g_cave);
        aalto2mod::logLine(moveListInstalled ? "installed move-list" : "skip move-list");
    }
}

} // namespace

namespace aalto2mod {

// True when the params hook installed, so osc/fm, osc/am and osc/timbre_mod exist
// and later hooks can address them.
bool paramsHookInstalled()
{
    return g_paramsInstalled;
}

} // namespace aalto2mod

// Runs when the dylib is loaded. A patched bundle therefore installs its hooks as
// soon as it is opened by any host, before the first plugin instance is built.
//
// Nothing that installHooks throws gets out of here. An exception loose in a load
// constructor ends in std::terminate, inside the host's own load of the plugin; the
// hooks installed before it are a safe partial set, and the plugin runs without the
// others. The handler cannot throw either: building its line allocates, and that is
// caught too.
__attribute__((constructor)) void onLoad()
{
    try {
        installHooks();
    }
    catch (...) {
        try {
            aalto2mod::logLine(
                "onLoad: stopped by an exception. The hooks installed before it "
                "stay; the others are missing and the plugin runs without them."
            );
        }
        catch (...) {
            // Nothing more can be said. Dropping the line beats terminating the host.
        }
    }
}
