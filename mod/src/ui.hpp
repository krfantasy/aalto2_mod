#pragma once

// The oscillator panel, where AaltoSynthView::makeOscWidgets returns.
//
// aalto2mod_stub_osc_ui hands onOscWidgets the view and the rectangle of the oscillator
// section, after every stock widget of the panel has been built. Two things happen
// there. The probe logs two lines — the section rectangle and the view's floats — and,
// only when AALTO2MOD_UI_PROBE is set at load time, one line per widget of the two
// collections the panel's labels and controls live in. Then addOscToggles adds the
// three toggles of the mod parameters, FM, AM and timbre, with a caption above each.
//
// GUI thread: everything here may allocate and log. The plugin is reached only through
// the ml::Api table a function is handed — read by the probe, called by addOscToggles
// — so the unit tests run it all against the fake table.

#include "log.hpp"
#include "ml_types.hpp"
#include "ui_layout.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace aalto2mod {

// ---- the section rectangle ------------------------------------------------------------------

// The rectangle makeOscWidgets received, without the vptr of the plugin's 24-byte
// ml::Rect. The four numbers are in grid cells.
struct SectionRect {
    float x, y, w, h;
};

SectionRect readSectionRect(const void* rect);

// ---- the collections of widgets -------------------------------------------------------------

// A Tree of a Collection<ml::Widget>, with only the fields named that the walk reads.
// The end node is the second word itself: its address is tree + 8, it is the root's
// parent, and its own word is the root.
struct WidgetTree {
    const void* begin; // the first node in key order, or the end node while empty
    const void* root;  // the end node's word
    uint64_t size;     // the node count
    const void* value; // unused at the top of a collection
};

// A node of that tree. Its three std::map links come first, then the key and, at
// +0x28, the Tree of the rest of the widget's name, whose value is the widget's
// unique_ptr: null for a node whose name has more than one segment left, whose widgets
// are one level down.
struct WidgetNode {
    const WidgetNode* left;
    const WidgetNode* right;
    const WidgetNode* parent;
    const void* colour;
    uint64_t key;
    const void* childTreeBegin;
    const void* childTreeEnd;
    uint64_t childTreeSize;
    const void* widget;
};

static_assert(sizeof(WidgetTree) == b203::kTreeBytes);
static_assert(offsetof(WidgetTree, begin) == b203::kTreeBeginOffset);
static_assert(offsetof(WidgetTree, root) == b203::kTreeEndNodeOffset);
static_assert(offsetof(WidgetTree, size) == b203::kTreeSizeOffset);
static_assert(offsetof(WidgetTree, value) == b203::kTreeValueOffset);
static_assert(sizeof(WidgetNode) == b203::kNodeBytes);
static_assert(offsetof(WidgetNode, left) == b203::kNodeLeftOffset);
static_assert(offsetof(WidgetNode, right) == b203::kNodeRightOffset);
static_assert(offsetof(WidgetNode, parent) == b203::kNodeParentOffset);
static_assert(offsetof(WidgetNode, key) == b203::kNodeKeyOffset);
static_assert(offsetof(WidgetNode, childTreeBegin) == b203::kNodeChildTreeOffset);
static_assert(
    offsetof(WidgetNode, childTreeEnd) == b203::kNodeChildTreeOffset + b203::kTreeEndNodeOffset
);
static_assert(offsetof(WidgetNode, widget) == b203::kNodeValueOffset);

// The node after `node` in key order. The end node comes back once `node` is the last
// one: the root's parent is the end node, whose word is the root, so the climb stops
// at the root as it does at any left child.
inline const WidgetNode* nextWidgetNode(const WidgetNode* node)
{
    if (node->right != nullptr) {
        const WidgetNode* leftmost = node->right;
        while (leftmost->left != nullptr) {
            leftmost = leftmost->left;
        }
        return leftmost;
    }
    const WidgetNode* parent = node->parent;
    while (parent != nullptr && parent->left != node) {
        node = parent;
        parent = node->parent;
    }
    return parent;
}

// What a walk stepped through, the node count the tree claims for itself, and how it
// ended. `reachedEnd` is true when the walk ended at the tree's end node. A walk stopped
// before it has `hitNodeBound` true when the node count the tree claims stopped it, and
// false when a null link did, which a malformed tree can do. A walk stopped by the bound
// can still have walked as many nodes as the tree claims; reachedEnd tells the two apart.
struct WidgetWalk {
    size_t nodes;
    uint64_t treeSize;
    bool reachedEnd;
    bool hitNodeBound;
};

// Calls visit(widget), in key order, for every node of `collection` that holds a widget,
// and returns what it walked. A node without one is stepped over. A collection nothing
// was ever added to holds a null Tree and is walked zero times; that counts as complete,
// with `reachedEnd` true and `hitNodeBound` false. A walk of a real tree ends at the end
// node, and never takes more steps than the node count the tree claims; `reachedEnd` and
// `hitNodeBound` say whether the end node, the bound or a null link ended it. That bound
// is on the steps only: inside one step, the descent to the leftmost node and the climb
// up from a parent follow the tree's pointers as far as those go, without a limit of
// their own.
template <class Visitor> WidgetWalk forEachWidget(const void* collection, Visitor&& visit)
{
    const auto* const* slot = static_cast<const WidgetTree* const*>(collection);
    const WidgetTree* tree = *slot;
    if (tree == nullptr) {
        // Nothing was ever added: there is no tree whose end node could be missed.
        return {0, 0, true, false};
    }
    const auto* end = reinterpret_cast<const WidgetNode*>(&tree->root);
    const auto* node = static_cast<const WidgetNode*>(tree->begin);
    size_t nodes = 0;
    for (
        ; node != nullptr && node != end && nodes < tree->size; node = nextWidgetNode(node), ++nodes
    ) {
        if (node->widget != nullptr) {
            visit(node->widget);
        }
    }
    // The loop leaves at the end node, on the node count the tree claims, or on a null
    // link. Only the last two stop the walk short; hitNodeBound tells them apart.
    const bool reachedEnd = node == end;
    const bool hitNodeBound = !reachedEnd && node != nullptr;
    return {nodes, tree->size, reachedEnd, hitNodeBound};
}

// ---- the properties of a widget -------------------------------------------------------------

// The Value of the property `name` of `widget`, or null when there is no widget or no
// table entry to ask. The plugin answers every path, one the widget lacks included:
// then with one shared Value whose type is undefined.
const ml::Value* widgetProperty(const ml::Api& api, const void* widget, const char* name);

// True when the property is a float, or a float array of exactly `count` floats. Only
// then is anything written to `out`.
bool widgetFloats(
    const ml::Api& api, const void* widget, const char* name, float* out, size_t count
);

// True when the property is a text. `text` then holds a copy of it, read through
// dataPtr and never past the byte count the Value names.
bool widgetText(const ml::Api& api, const void* widget, const char* name, std::string* text);

// ---- one line per widget --------------------------------------------------------------------

// One line for a widget that has a text, the labels: the text, its bounds and its text
// size. Empty for a widget without a text, and for no widget, so that a dump can skip
// it. What cannot be read is written as ? rather than guessed.
std::string describeTextWidget(const ml::Api& api, const void* widget);

// One line for a widget that has a param, the toggles and every other control: the
// param, its bounds and its size. Empty for a widget without a param.
std::string describeParamWidget(const ml::Api& api, const void* widget);

// ---- the probe ------------------------------------------------------------------------------

// Reads AALTO2MOD_UI_PROBE. Called once, from the load constructor, like the flags of
// the oscillator probe.
void readUiProbeFlag();

// True when AALTO2MOD_UI_PROBE was set when readUiProbeFlag last ran.
bool uiProbeEnabled();

// The probe. Always writes two lines to `log`: the section rectangle, and the floats of
// the view that the stock widgets are made from — the bounds and the size of a toggle,
// the size and the offset of a label. With the UI probe on it also writes one line per
// widget with a text in the collection at *(view + 8) + 0x218 and one per widget with a
// param in the one at + 0x210, each collection followed by a count: how many of its
// widgets were written, how many nodes were walked, how many the tree claims and how the
// walk ended — at the end node, at the node bound or on a null link.
void logOscPanelGeometry(
    const ml::Api& api, const void* view, const void* rect, const LogSink& log
);

// ---- the FM, AM and timbre toggles -----------------------------------------------------------

// How many properties a toggle is made from: bounds, size, color, indicator and param.
constexpr size_t kToggleValueCount = 5;

// Builds the five properties of one toggle into `values`, in the order the stock code
// gives them (makeInputWidgets, 0x5bed0–0x5bfe4): bounds, the four floats of a
// rectangle in cells; size, the side of the square; color, indicator and param, texts.
//
// The values are built in the storage given and never moved: an inline Value's dataPtr
// points at the Value itself. The caller destroys them with api.valueDtor once the
// plugin has copied them, through the object that holds them.
void makeToggleValues(
    const ml::Api& api, std::array<ml::NamedValue, kToggleValueCount>& values, const Rect& bounds,
    float size, const char* color, const char* indicator, const char* param
);

// Adds the three toggles and their labels to the panel, one after the other from left
// to right. Each toggle goes through api.addUniqueToggle to the collection at
// *(view + 8) + 0x210, with the properties makeToggleValues builds, so that the plugin
// binds it to its parameter like a stock one. Each label goes through
// api.addControlLabel above its square; the plugin files it in the collection at
// + 0x218 itself. `lev` points to the section's rectangle: everything is placed from
// its top-left corner. One line goes to `log` per toggle added.
void addOscToggles(const ml::Api& api, void* view, const void* lev, const LogSink& log);

// ---- the hook's two steps ---------------------------------------------------------------------

// What the osc-ui hook does, in order: the probe's lines, then the toggles. Each step
// is on its own: when one throws, one line names it and the other still runs. Nothing
// a step throws gets past this function.
void logOscPanelAndAddToggles(const ml::Api& api, void* view, const void* lev, const LogSink& log);

} // namespace aalto2mod

// The osc-ui hook entry, called from aalto2mod_stub_osc_ui with the view and the
// rectangle of the oscillator section, where makeOscWidgets returns. It may allocate
// and log: it runs on the GUI thread, once per plugin instance. It lets no exception
// out.
extern "C" void onOscWidgets(void* view, const void* lev);
