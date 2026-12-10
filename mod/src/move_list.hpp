#pragma once

// The list of parameters a popup's arrows move it along, and how the three mod
// parameters get into it.
//
// A popup that a parameter's widget opens has two arrows, ← and →, that close it and
// open the popup of a neighbouring parameter instead. ml::PopupsLayer, a base of
// AaltoSynthView, looks the neighbours up in a std::vector<ml::Path> of its own: a
// parameter the list does not hold has no neighbours, and its popup shows both arrows
// greyed out (PopupsLayer::findAdjacentEligibleParam, 0x157ef4).
//
// The stock list is literal. AaltoSynthView::makeWidgets turns the texts of 88
// parameter names into paths and stores them in the vector (0x7591c–0x78714), and no
// other code of the slice changes it. So the osc-ui hook cannot add to it: it runs
// before the list is made. aalto2mod_stub_move_list hands onSetupWidgets the view
// where AaltoSynthView::setupWidgets is entered instead — makeWidgets calls it as its
// last act (0x793a8), with the list stored — and addModParamsToViewMoveList puts the
// three parameters after osc/mod_out, the last of the oscillator's, in the order of
// their toggles from left to right.
//
// GUI thread: everything here may allocate and log. The plugin is reached only through
// the ml::Api table a function is handed, so the unit tests run it against the fake.

#include "log.hpp"
#include "ml_types.hpp"

namespace aalto2mod {

// The vector at view + b203::kViewMoveListOffset: a std::vector<ml::Path>, of which
// only its three pointers matter here, and which the plugin code reads raw.
struct MoveList {
    ml::Path* begin;
    ml::Path* end;
    ml::Path* cap;
};

// Puts the three mod parameters — osc/am, osc/timbre_mod and osc/fm — into `list`,
// right after osc/mod_out, each one only when the list does not hold it yet. A list
// without osc/mod_out is left as it is: there is no place marked for them then.
//
// The new elements come from api.runtimePath, the call the stock code makes for its
// own, and the stock elements move as they are, byte for byte. The list grows the way
// libc++'s vector does (::operator new for the new buffer, ::operator delete for the
// old one, capacity max(2 * capacity, size + added)), so that PopupsLayer's destructor
// can still free it.
//
// One line goes to `log`: what was added, or why nothing was. Nothing this throws
// leaves the list changed: the old buffer goes back only once the new one is complete.
void addModParamsToMoveList(const ml::Api& api, MoveList* list, const LogSink& log);

// The same, with the list that `view` holds at b203::kViewMoveListOffset. A view
// without a list has one line to say so, and a null view is not touched.
void addModParamsToViewMoveList(const ml::Api& api, void* view, const LogSink& log);

} // namespace aalto2mod

// The move-list hook entry, called from aalto2mod_stub_move_list with the view, where
// AaltoSynthView::setupWidgets is entered. It may allocate and log: it runs on the GUI
// thread, once per plugin instance. It lets no exception out.
extern "C" void onSetupWidgets(void* view);
