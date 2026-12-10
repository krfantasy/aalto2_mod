#pragma once

// Building parameter descriptions in the exact shape of the plugin's own, and
// appending them to the description vector inside the plugin's constructor.

#include "ml_types.hpp"

#include <array>
#include <cstddef>

namespace aalto2mod {

// The description list in AaltoSynth's constructor frame is a
// std::vector<std::unique_ptr<ml::PropertyTree>>; only its three pointers matter
// here, and the plugin code after the hook reads them raw.
struct RawVector {
    void** begin;
    void** end;
    void** cap;
};

// How many properties one toggle parameter is described by.
constexpr size_t kDescriptionValueCount = 4;

// How many properties the lock of one is described by.
constexpr size_t kLockDescriptionValueCount = 5;

// The four properties of one toggle parameter, in the stock order of seq/loop:
// name (text), range (float array {0, 1}), real_default (float), automatable (int 1).
// The last is what puts the parameter in the host's list.
//
// The values are built in the storage given, `values`, and never moved: an inline
// Value's dataPtr points at the Value itself, so it has to be built where it stays. The
// caller destroys them with api.valueDtor once the tree has copied them, through the
// object that holds them — never through a bitwise copy, whose dataPtr still points at
// the original (see addModParamDescriptions).
void makeDescription(
    const ml::Api& api, std::array<ml::NamedValue, kDescriptionValueCount>& values,
    const char* name, float realDefault
);

// Builds the five properties of one lock into `values`, in the stock order of the pass
// that makes them (buildSynthParameters, 0x196bc–0x19884): name (text), real_default
// (float 0), view_param (int 1), units (text "list") and listitems (text "off/on").
// `name` is the lock's own path as a text, "<parameter>/lock".
//
// Each lockable parameter has one. The popup of a parameter enables its `locks` button
// only when the processor knows "<parameter>/lock" (PopupsLayer::sendParamsToPopup,
// 0x155a68), and a lock left on keeps a patch from overwriting the parameter when it
// is loaded.
//
// view_param is what the stock code marks a lock with: paramIsLockable then answers
// that the lock itself is not lockable, so no lock of a lock is made. And like every
// stock lock it has no `automatable`, so the host's list leaves it out.
//
// The values are built in the storage given, as makeDescription's are, and destroyed
// the same way.
void makeLockDescription(
    const ml::Api& api, std::array<ml::NamedValue, kLockDescriptionValueCount>& values,
    const char* name
);

// Pushes `tree` at the end of `vector`, growing it the way libc++'s vector does:
// ::operator new for the new buffer and ::operator delete for the old one, capacity
// max(2 * capacity, size + 1).
void appendDescription(RawVector& vector, void* tree);

// Appends to `list`, in order, the three mod parameters — osc/fm (default 1.0),
// osc/am (0.0) and osc/timbre_mod (0.0) — and then the lock of each: osc/fm/lock,
// osc/am/lock and osc/timbre_mod/lock. The stock list has its locks after its
// parameters the same way. Each tree is operatorNew(88) memory initialized by
// propertyTreeCtor, owned by the vector's unique_ptrs afterwards.
void addModParamDescriptions(const ml::Api& api, RawVector* list);

} // namespace aalto2mod

// The params hook entry, called from aalto2mod_stub_ctor with the address of the
// description vector in the plugin constructor's frame. It may allocate and log: it
// runs in the constructor on the loading thread, never on the audio thread.
extern "C" void onCtorParams(aalto2mod::RawVector* list);
