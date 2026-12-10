#include "move_list.hpp"

#include "aalto_build.hpp"
#include "log.hpp"

#include <array>
#include <cstring>
#include <new>
#include <string>

// What runs where AaltoSynthView::setupWidgets is entered, once per plugin instance,
// after makeWidgets stored the list the popups' arrows step through (move_list.hpp).
//
// addModParamsToMoveList puts the three mod parameters after osc/mod_out. It reads the
// list once to find where that parameter stands and which of the three the list holds
// already. Then one new buffer gets everything up to osc/mod_out, the parameters that
// were missing, and the rest; the old buffer is released, and the list points at the
// new one. The paths move as the bytes they are: nothing of a stock element is changed.

namespace aalto2mod {
namespace {

// Every line of the hook starts with this, so that all of them can be told from the
// other lines in the log.
constexpr const char* kLogPrefix = "move-list";

// The three mod parameters in the order they go into the list: that of their toggles
// from left to right (ui.cpp, kOscToggles).
constexpr const char* const kModParams[] = {"osc/am", "osc/timbre_mod", "osc/fm"};
constexpr size_t kModParamCount = sizeof kModParams / sizeof kModParams[0];

// The stock parameter they follow: the last of the oscillator's in the list, where
// makeWidgets goes on to the gate's (0x7591c–0x78640).
constexpr const char* const kAfter = "osc/mod_out";

// True when `element` holds exactly the path `path`. An element whose size is no size
// a path has is unlike any path, and is compared without anything being read past it.
bool holdsPath(const ml::Path& element, const ml::Path& path)
{
    if (element.size != path.size || element.size > b203::kPathElementCount) {
        return false;
    }
    return std::memcmp(
               element.elements, path.elements, element.size * sizeof element.elements[0]
           ) == 0;
}

} // namespace

void addModParamsToMoveList(const ml::Api& api, MoveList* list, const LogSink& log)
{
    if (list == nullptr) {
        return;
    }

    // The paths, made the way the stock code makes its own: by the plugin's runtimePath.
    // They are made before the list is read, so that the list is touched only when they
    // all stand.
    const ml::Path after = api.runtimePath(kAfter);
    std::array<ml::Path, kModParamCount> modParams{};
    for (size_t j = 0; j < kModParamCount; ++j) {
        modParams[j] = api.runtimePath(kModParams[j]);
    }

    ml::Path* const begin = list->begin;
    ml::Path* const end = list->end;
    ml::Path* const cap = list->cap;
    if (begin == nullptr || end == nullptr || cap == nullptr || end < begin || cap < end) {
        log(std::string(kLogPrefix) + ": no list of parameters to add to; nothing added");
        return;
    }
    const size_t size = static_cast<size_t>(end - begin);

    // One walk through the list: where osc/mod_out stands — `size` when it does not —
    // and which of the three the list holds already, wherever that is.
    size_t at = size;
    std::array<bool, kModParamCount> present{};
    for (size_t i = 0; i < size; ++i) {
        if (holdsPath(begin[i], after)) {
            at = i;
        }
        for (size_t j = 0; j < kModParamCount; ++j) {
            present[j] = present[j] || holdsPath(begin[i], modParams[j]);
        }
    }
    if (at == size) {
        log(std::string(kLogPrefix) + ": none of the " + std::to_string(size) +
            " params is " + kAfter + "; nothing added");
        return;
    }

    std::array<size_t, kModParamCount> missing{};
    size_t missingCount = 0;
    for (size_t j = 0; j < kModParamCount; ++j) {
        if (!present[j]) {
            missing[missingCount] = j;
            ++missingCount;
        }
    }
    if (missingCount == 0) {
        log(std::string(kLogPrefix) + ": the mod parameters are in the " + std::to_string(size) +
            " params already; nothing added");
        return;
    }

    // libc++ growth: new capacity = max(2 * capacity, size + added) elements, as
    // appendDescription (params.cpp) grows the description vector. The buffers come from
    // ::operator new and go back through ::operator delete, as the plugin's own vector's
    // do: makeWidgets allocates with operator new (0x78694) and PopupsLayer's destructor
    // frees what it finds with operator delete (0x83220–0x8322c), with no element
    // destructor to run for a path.
    const size_t capacity = static_cast<size_t>(cap - begin);
    size_t newCapacity = 2 * capacity;
    if (newCapacity < size + missingCount) {
        newCapacity = size + missingCount;
    }
    auto* const fresh = static_cast<ml::Path*>(::operator new(newCapacity * sizeof(ml::Path)));

    // Up to osc/mod_out, then the parameters that were missing, then the rest.
    std::memcpy(fresh, begin, (at + 1) * sizeof(ml::Path));
    const size_t rest = size - at - 1;
    for (size_t k = 0; k < missingCount; ++k) {
        fresh[at + 1 + k] = modParams[missing[k]];
    }
    if (rest > 0) {
        std::memcpy(fresh + at + 1 + missingCount, begin + at + 1, rest * sizeof(ml::Path));
    }
    ::operator delete(begin);

    list->begin = fresh;
    list->end = fresh + size + missingCount;
    list->cap = fresh + newCapacity;

    std::string line = std::string(kLogPrefix) + ": added ";
    for (size_t k = 0; k < missingCount; ++k) {
        if (k > 0) {
            line += ", ";
        }
        line += kModParams[missing[k]];
    }
    log(line + " after " + kAfter + ": " + std::to_string(size) + " -> " +
        std::to_string(size + missingCount) + " params");
}

void addModParamsToViewMoveList(const ml::Api& api, void* view, const LogSink& log)
{
    if (view == nullptr) {
        log(std::string(kLogPrefix) + ": no list of parameters to add to; nothing added");
        return;
    }
    // The list is the view's own std::vector<ml::Path>, at the offset the address table
    // names; its three pointers are read and written where it lies.
    auto* const list = reinterpret_cast<MoveList*>(
        static_cast<unsigned char*>(view) + b203::kViewMoveListOffset
    );
    addModParamsToMoveList(api, list, log);
}

} // namespace aalto2mod

// The move-list hook entry, called from aalto2mod_stub_move_list at global scope with C
// linkage. It may allocate and log: it runs on the GUI thread, once per plugin
// instance, when the editor is built. No exception gets past it for the plugin's code
// to find.
extern "C" void onSetupWidgets(void* view)
{
    try {
        const auto log = [](const std::string& line) { aalto2mod::logLine(line); };
        aalto2mod::addModParamsToViewMoveList(aalto2mod::ml::pluginApi(), view, log);
    }
    catch (...) {
        aalto2mod::logLine("onSetupWidgets: failed to add the mod parameters to the move list");
    }
}
