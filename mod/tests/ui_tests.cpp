#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "fake_api.hpp"
#include "ui.hpp"
#include "ui_layout.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>

// The plugin's memory is faked below in byte buffers, and their offsets are written
// out here on purpose instead of being taken from aalto_build.hpp: these tests are only
// worth something if they can disagree with the address table. Every buffer that the
// code under test reads as a plugin struct is alignas(8): those structs hold pointers
// and uint64_t counts, so the plugin aligns them to 8, and a buffer of natural
// alignment would hand out misaligned structs.
namespace {

using aalto2mod::ml::fakeProperty;
using aalto2mod::ml::Value;

// Writes `value` to `buffer` at `offset`.
template <class T> void put(unsigned char* buffer, size_t offset, const T& value)
{
    std::memcpy(buffer + offset, &value, sizeof value);
}

// The plugin's 24-byte ml::Rect as makeOscWidgets receives it: eight bytes of vptr,
// then x, y, w and h.
class FakeRect {
public:
    FakeRect(float x, float y, float w, float h)
    {
        put(bytes_, 0, uint64_t{0x486e98}); // the vptr; the probe has no business reading it
        put(bytes_, 8, x);
        put(bytes_, 12, y);
        put(bytes_, 16, w);
        put(bytes_, 20, h);
    }
    const void* self() const
    {
        return bytes_;
    }

private:
    alignas(8) unsigned char bytes_[24] = {};
};

// A Collection<ml::Widget> with its tree, in one byte buffer at the plugin's offsets.
// The collection is one word, the Tree*. The tree holds its first node in key order at
// +0, the end node at +8 — the word itself, whose own content is the root — and its
// node count at +0x10. A node is 72 bytes: left child at +0, right child at +8, parent
// at +0x10, widget pointer at +0x40. The end node is given the room of a whole node, so
// that the widget slot at its +0x40 can hold a sentinel that no correct walk hands out.
class FakeCollection {
public:
    static constexpr size_t kMaxNodes = 7;

    // The two children of a node, by key: key i sorts before key j whenever i < j. -1 is
    // no child. Exactly one node must be nobody's child; it becomes the root.
    struct Children {
        int left;
        int right;
    };

    explicit FakeCollection(std::initializer_list<Children> children)
    {
        const Children* links = children.begin();
        const size_t count = children.size();
        put(collection_, 0, static_cast<const void*>(tree_));
        for (size_t i = 0; i < count; ++i) {
            names_[i] = static_cast<char>('a' + i);
            link(i, 0, links[i].left);
            link(i, 8, links[i].right);
            setWidget(i, &names_[i]);
        }

        size_t root = 0;
        for (size_t i = 0; i < count; ++i) {
            size_t parents = 0;
            for (size_t j = 0; j < count; ++j) {
                parents += size_t{links[j].left == int(i)} + size_t{links[j].right == int(i)};
            }
            if (parents == 0) {
                root = i;
            }
        }
        // The root hangs under the end node, and the end node's word is the root.
        put(node(root), 0x10, static_cast<const void*>(tree_ + 8));
        put(tree_ + 8, 0, static_cast<const void*>(node(root)));
        size_t first = root;
        while (links[first].left >= 0) {
            first = static_cast<size_t>(links[first].left);
        }
        put(tree_, 0, static_cast<const void*>(node(first)));
        put(tree_, 0x10, uint64_t{count});
        put(tree_ + 8, 0x40, static_cast<const void*>(&kEndSentinel));
    }

    const void* collection() const
    {
        return collection_;
    }

    // Points the widget of the node with key `key` elsewhere, or nowhere.
    void setWidget(size_t key, const void* widget)
    {
        put(node(key), 0x40, widget);
    }

    // Points the parent of the node with key `key` elsewhere than its stock link, to
    // model a tree whose links stop short of the end node.
    void setParent(size_t key, const void* parent)
    {
        put(node(key), 0x10, parent);
    }

    // Claims `size` nodes, whatever the tree really holds.
    void claimSize(uint64_t size)
    {
        put(tree_, 0x10, size);
    }

private:
    static inline char kEndSentinel = '!';

    unsigned char* node(size_t key)
    {
        return nodes_[key];
    }

    // Child `child` of node `key` in the slot at `offset`, unless it is -1.
    void link(size_t key, size_t offset, int child)
    {
        if (child >= 0) {
            const size_t below = static_cast<size_t>(child);
            put(node(key), offset, static_cast<const void*>(node(below)));
            put(node(below), 0x10, static_cast<const void*>(node(key)));
        }
    }

    alignas(8) unsigned char collection_[8] = {};
    alignas(8) unsigned char tree_[8 + 0x48] = {}; // the first node, then the end node's room
    alignas(8) unsigned char nodes_[kMaxNodes][0x48] = {};
    char names_[kMaxNodes] = {};
};

// Seven keys a…g as a balanced tree: d is the root over b and f, and a, c, e and g are
// the leaves.
constexpr FakeCollection::Children kBalanced[7] = {
    {-1, -1}, {0, 2}, {-1, -1}, {1, 5}, {-1, -1}, {4, 6}, {-1, -1},
};

// Walks `collection` and returns the widgets it visited, by name and in order: a to g
// for the nodes' own widgets, ! for the end node's sentinel.
std::string walked(const void* collection, aalto2mod::WidgetWalk* result = nullptr)
{
    std::string visited;
    const aalto2mod::WidgetWalk walk =
        aalto2mod::forEachWidget(collection, [&visited](const void* widget) {
            visited.push_back(*static_cast<const char*>(widget));
        });
    if (result != nullptr) {
        *result = walk;
    }
    return visited;
}

// A widget as the probe sees it: eight bytes of object, then its PropertyTree. Only the
// two addresses matter.
class FakeWidget {
public:
    const void* self() const
    {
        return bytes_;
    }
    const void* propertyTree() const
    {
        return bytes_ + 8;
    }

private:
    alignas(8) unsigned char bytes_[32] = {};
};

// Registers a label as addControlLabel makes one: a text, bounds and a text size.
void makeLabel(
    const aalto2mod::ml::Api& api, const FakeWidget& widget, const char* text,
    std::initializer_list<float> bounds
)
{
    api.valueFromCString(&fakeProperty(widget.propertyTree(), "text"), text);
    api.valueFromFloats(&fakeProperty(widget.propertyTree(), "bounds"), bounds);
    api.valueFromFloat(&fakeProperty(widget.propertyTree(), "text_size"), 0.125f);
}

// Registers a toggle as makeInputWidgets makes one: a param, bounds and a size.
void makeToggle(
    const aalto2mod::ml::Api& api, const FakeWidget& widget, const char* param,
    std::initializer_list<float> bounds, float size
)
{
    api.valueFromCString(&fakeProperty(widget.propertyTree(), "param"), param);
    api.valueFromFloats(&fakeProperty(widget.propertyTree(), "bounds"), bounds);
    api.valueFromFloat(&fakeProperty(widget.propertyTree(), "size"), size);
}

// AaltoSynthView with the object at view + 8 that owns the widget collections, in two
// byte buffers at the plugin's offsets. The width and the height of a stock toggle's
// bounds and its size are floats at +0x1020, +0x1024 and +0x1028; the size and the
// offset of a control label are two floats each at +0xe98 and +0xeb0. The two
// collections are members of the owner, at +0x210 and +0x218: each is the one word a
// collection is, its Tree*.
class FakeView {
public:
    FakeView(const void* toggles, const void* labels)
    {
        const void* owner = owner_;
        put(view_, 8, owner);
        std::memcpy(owner_ + 0x210, toggles, 8);
        std::memcpy(owner_ + 0x218, labels, 8);
    }

    void setGeometry(
        float toggleBoundsW, float toggleBoundsH, float toggleSize, float labelW, float labelH,
        float labelOffsetX, float labelOffsetY
    )
    {
        put(view_, 0x1020, toggleBoundsW);
        put(view_, 0x1024, toggleBoundsH);
        put(view_, 0x1028, toggleSize);
        put(view_, 0xe98, labelW);
        put(view_, 0xe9c, labelH);
        put(view_, 0xeb0, labelOffsetX);
        put(view_, 0xeb4, labelOffsetY);
    }

    const void* self() const
    {
        return view_;
    }

    // The view as the functions that add to it receive it.
    void* view()
    {
        return view_;
    }

    // The collection `offset` bytes into the object at view + 8: what the plugin's code
    // hands add_unique and addControlLabel.
    const void* collectionAt(size_t offset) const
    {
        return owner_ + offset;
    }

private:
    static constexpr size_t kViewBytes = 0x102c; // through the stock toggle size
    static constexpr size_t kOwnerBytes = 0x220; // through the label collection
    alignas(8) unsigned char view_[kViewBytes] = {};
    alignas(8) unsigned char owner_[kOwnerBytes] = {};
};

// Collects the lines a probe writes, in the order it writes them.
class Lines {
public:
    aalto2mod::LogSink sink()
    {
        return [this](const std::string& line) { lines_.push_back(line); };
    }
    const std::vector<std::string>& lines() const
    {
        return lines_;
    }

private:
    std::vector<std::string> lines_;
};

// The lines as one text, a line each, so that a failing CHECK shows them.
std::string joined(const std::vector<std::string>& lines)
{
    std::string text;
    for (const std::string& line : lines) {
        text += line;
        text += '\n';
    }
    return text;
}

} // namespace

// ---- the rectangle of the section -----------------------------------------------------------

TEST(readSectionRect_reads_x_y_w_h_behind_the_rect_header)
{
    // The oscillator section as makeWidgets hands it to makeOscWidgets.
    const FakeRect rect(0.f, 4.5f, 3.f, 2.5f);

    const aalto2mod::SectionRect section = aalto2mod::readSectionRect(rect.self());

    CHECK_EQ(section.x, 0.f);
    CHECK_EQ(section.y, 4.5f);
    CHECK_EQ(section.w, 3.f);
    CHECK_EQ(section.h, 2.5f);
}

// ---- the walk through a collection -----------------------------------------------------------

TEST(forEachWidget_visits_a_balanced_tree_in_key_order)
{
    const FakeCollection tree(
        {kBalanced[0], kBalanced[1], kBalanced[2], kBalanced[3], kBalanced[4], kBalanced[5],
         kBalanced[6]}
    );
    aalto2mod::WidgetWalk walk{99, 99, false, false};

    CHECK_EQ(walked(tree.collection(), &walk), std::string("abcdefg"));
    // Every node was stepped through, as many as the tree says it has.
    CHECK_EQ(walk.nodes, size_t{7});
    CHECK_EQ(walk.treeSize, uint64_t{7});
    CHECK(walk.reachedEnd);
    CHECK(!walk.hitNodeBound);
}

TEST(forEachWidget_walks_chains_and_a_single_node_up_to_the_end_node)
{
    // Three keys in a chain of right children: the last one climbs two parents before it
    // finds a node that is not its parent's right child.
    const FakeCollection rightChain({{-1, 1}, {-1, 2}, {-1, -1}});
    // The same keys in a chain of left children under the last one: the first node is
    // the deepest leaf, and every step is one parent up.
    const FakeCollection leftChain({{-1, -1}, {0, -1}, {1, -1}});
    // One node: the root's parent is the end node at once.
    const FakeCollection single({{-1, -1}});
    aalto2mod::WidgetWalk walk{99, 99, false, false};

    CHECK_EQ(walked(rightChain.collection(), &walk), std::string("abc"));
    CHECK_EQ(walk.nodes, size_t{3});
    CHECK_EQ(walk.treeSize, uint64_t{3});
    CHECK(walk.reachedEnd);
    CHECK(!walk.hitNodeBound);
    CHECK_EQ(walked(leftChain.collection(), &walk), std::string("abc"));
    CHECK_EQ(walk.nodes, size_t{3});
    CHECK(walk.reachedEnd);
    CHECK(!walk.hitNodeBound);
    CHECK_EQ(walked(single.collection(), &walk), std::string("a"));
    CHECK_EQ(walk.nodes, size_t{1});
    CHECK(walk.reachedEnd);
    CHECK(!walk.hitNodeBound);
    // None of them handed out the end node's sentinel: it is not in any of the names.
}

TEST(forEachWidget_steps_over_a_node_whose_widget_pointer_is_null)
{
    FakeCollection tree(
        {kBalanced[0], kBalanced[1], kBalanced[2], kBalanced[3], kBalanced[4], kBalanced[5],
         kBalanced[6]}
    );
    // The root holds a name with several segments: no widget of its own, the widgets
    // are one level down.
    tree.setWidget(3, nullptr);
    aalto2mod::WidgetWalk walk{99, 99, false, false};

    CHECK_EQ(walked(tree.collection(), &walk), std::string("abcefg"));
    // The node without a widget is still stepped through: all seven are walked.
    CHECK_EQ(walk.nodes, size_t{7});
    CHECK_EQ(walk.treeSize, uint64_t{7});
    CHECK(walk.reachedEnd);
    CHECK(!walk.hitNodeBound);
}

TEST(forEachWidget_walks_nothing_when_nothing_was_ever_added)
{
    // A collection is one word, the Tree*, and it is null until add_unique first runs:
    // there is nothing to walk, and the walk counts as complete.
    const void* noTree = nullptr;
    alignas(8) unsigned char emptyCollection[8] = {};
    put(emptyCollection, 0, noTree);
    // A tree that exists but holds no node: its first node is its end node.
    alignas(8) unsigned char emptyTree[0x20] = {};
    put(emptyTree, 0, static_cast<const void*>(emptyTree + 8));
    put(emptyTree + 8, 0, noTree);
    alignas(8) unsigned char collectionOfEmptyTree[8] = {};
    put(collectionOfEmptyTree, 0, static_cast<const void*>(emptyTree));
    aalto2mod::WidgetWalk walk{99, 99, false, false};

    CHECK_EQ(walked(emptyCollection, &walk), std::string(""));
    CHECK_EQ(walk.nodes, size_t{0});
    CHECK_EQ(walk.treeSize, uint64_t{0});
    CHECK(walk.reachedEnd);
    CHECK(!walk.hitNodeBound);
    CHECK_EQ(walked(collectionOfEmptyTree, &walk), std::string(""));
    CHECK_EQ(walk.nodes, size_t{0});
    CHECK_EQ(walk.treeSize, uint64_t{0});
    CHECK(walk.reachedEnd);
    CHECK(!walk.hitNodeBound);
}

TEST(forEachWidget_steps_no_further_than_the_node_count_the_tree_claims)
{
    // A loop in a corrupted tree would never reach the end node. The node count bounds
    // the walk: here the chain has three nodes and the tree claims two.
    FakeCollection chain({{-1, 1}, {-1, 2}, {-1, -1}});
    chain.claimSize(2);
    aalto2mod::WidgetWalk walk{99, 99, false, false};

    CHECK_EQ(walked(chain.collection(), &walk), std::string("ab"));
    CHECK_EQ(walk.nodes, size_t{2});
    CHECK_EQ(walk.treeSize, uint64_t{2});
    // The two counts agree and the walk still did not reach the end node: the third node
    // stands between it and the end. Only reachedEnd tells that apart from a full walk,
    // and hitNodeBound says the claimed count is what stopped it.
    CHECK(!walk.reachedEnd);
    CHECK(walk.hitNodeBound);
}

TEST(forEachWidget_reports_a_null_link_stop_as_not_the_node_bound)
{
    // A malformed tree: a right chain of two nodes whose root hangs under nobody, so the
    // walk climbs from the second node to a null parent instead of the end node. It walks
    // both nodes the tree claims and still stops short of the end, on that null link and
    // not on the node bound.
    FakeCollection chain({{-1, 1}, {-1, -1}});
    chain.setParent(0, nullptr);
    aalto2mod::WidgetWalk walk{99, 99, false, false};

    CHECK_EQ(walked(chain.collection(), &walk), std::string("ab"));
    CHECK_EQ(walk.nodes, size_t{2});
    CHECK_EQ(walk.treeSize, uint64_t{2});
    CHECK(!walk.reachedEnd);
    CHECK(!walk.hitNodeBound);
}

// ---- the properties of a widget --------------------------------------------------------------

TEST(widgetProperty_is_undefined_for_a_property_the_widget_lacks)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    aalto2mod::ml::clearFakeProperties();
    const FakeWidget image; // an SVG image: no text, no bounds worth logging

    // The plugin answers every path, a missing one included, with a shared default Value.
    const Value* missing = aalto2mod::widgetProperty(api, image.self(), "text");
    CHECK(missing != nullptr);
    CHECK_EQ(missing->type, aalto2mod::ml::kUndefined);

    // Nothing can be read from it, and a refused read leaves its output alone.
    float floats[4] = {7.f, 7.f, 7.f, 7.f};
    CHECK(!aalto2mod::widgetFloats(api, image.self(), "bounds", floats, 4));
    CHECK_EQ(floats[2], 7.f);
    std::string text = "untouched";
    CHECK(!aalto2mod::widgetText(api, image.self(), "text", &text));
    CHECK_EQ(text, std::string("untouched"));

    // No widget at all: no property either, and nothing to ask when the table has no
    // treeValueAt.
    CHECK(aalto2mod::widgetProperty(api, nullptr, "text") == nullptr);
    const aalto2mod::ml::Api noTreeLookup{};
    CHECK(aalto2mod::widgetProperty(noTreeLookup, image.self(), "text") == nullptr);
    CHECK(!aalto2mod::widgetFloats(noTreeLookup, image.self(), "bounds", floats, 4));
    CHECK(!aalto2mod::widgetText(noTreeLookup, image.self(), "text", &text));
}

TEST(widgetFloats_reads_a_four_float_bounds_and_a_single_float)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    aalto2mod::ml::clearFakeProperties();
    FakeWidget modulator;
    makeLabel(api, modulator, "MODULATOR", {0.4375f, 6.4975f, 0.5f, 0.125f});

    float bounds[4] = {};
    CHECK(aalto2mod::widgetFloats(api, modulator.self(), "bounds", bounds, 4));
    CHECK_EQ(bounds[0], 0.4375f);
    CHECK_EQ(bounds[1], 6.4975f);
    CHECK_EQ(bounds[2], 0.5f);
    CHECK_EQ(bounds[3], 0.125f);

    float textSize = 0.f;
    CHECK(aalto2mod::widgetFloats(api, modulator.self(), "text_size", &textSize, 1));
    CHECK_EQ(textSize, 0.125f);

    // Only the count the value has: bounds are not two floats, a text size is not four,
    // and a text is no float at all.
    CHECK(!aalto2mod::widgetFloats(api, modulator.self(), "bounds", bounds, 2));
    CHECK(!aalto2mod::widgetFloats(api, modulator.self(), "text_size", bounds, 4));
    CHECK(!aalto2mod::widgetFloats(api, modulator.self(), "text", bounds, 1));

    // Another widget does not see this one's properties.
    const FakeWidget other;
    CHECK(!aalto2mod::widgetFloats(api, other.self(), "bounds", bounds, 4));
}

TEST(widgetText_reads_through_dataPtr_and_no_further_than_the_byte_count)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    aalto2mod::ml::clearFakeProperties();
    FakeWidget modulator;
    makeLabel(api, modulator, "MODULATOR", {0.4375f, 6.4975f, 0.5f, 0.125f});

    std::string text;
    CHECK(aalto2mod::widgetText(api, modulator.self(), "text", &text));
    CHECK_EQ(text, std::string("MODULATOR"));

    // A float is no text, a missing property is no text, and the output is left alone.
    CHECK(!aalto2mod::widgetText(api, modulator.self(), "text_size", &text));
    CHECK(!aalto2mod::widgetText(api, modulator.self(), "param", &text));
    CHECK_EQ(text, std::string("MODULATOR"));

    // A long text lives outside the Value: it is read through dataPtr.
    const std::string longText(100, 'x');
    Value& tooltip = fakeProperty(modulator.propertyTree(), "tooltip");
    tooltip.type = aalto2mod::ml::kText;
    tooltip.sizeInBytes = static_cast<uint32_t>(longText.size() + 1);
    tooltip.dataPtr = const_cast<char*>(longText.data());
    CHECK(aalto2mod::widgetText(api, modulator.self(), "tooltip", &text));
    CHECK_EQ(text, longText);

    // And no further than sizeInBytes says, whether or not a terminator is in the way.
    const char eightLetters[8] = {'a', 'b', 'c', 'd', 'e', 'f', 'g', '\0'};
    Value& cutShort = fakeProperty(modulator.propertyTree(), "h_align");
    cutShort.type = aalto2mod::ml::kText;
    cutShort.sizeInBytes = 4;
    cutShort.dataPtr = const_cast<char*>(eightLetters);
    CHECK(aalto2mod::widgetText(api, modulator.self(), "h_align", &text));
    CHECK_EQ(text, std::string("abcd"));
}

// ---- one line per widget ---------------------------------------------------------------------

TEST(describeTextWidget_names_the_text_its_bounds_and_its_text_size)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    aalto2mod::ml::clearFakeProperties();
    FakeWidget modulator, image, bare, odd;
    makeLabel(api, modulator, "MODULATOR", {0.4375f, 6.4975f, 0.5f, 0.125f});
    api.valueFromCString(&fakeProperty(image.propertyTree(), "file"), "osc.svg");

    CHECK_EQ(
        aalto2mod::describeTextWidget(api, modulator.self()),
        std::string("text=\"MODULATOR\" bounds=[0.4375 6.4975 0.5 0.125] text_size=0.125")
    );
    // A widget without a text has nothing to report, and neither has no widget at all.
    CHECK_EQ(aalto2mod::describeTextWidget(api, image.self()), std::string(""));
    CHECK_EQ(aalto2mod::describeTextWidget(api, nullptr), std::string(""));

    // A text whose bounds or size cannot be read says so instead of inventing numbers.
    api.valueFromCString(&fakeProperty(bare.propertyTree(), "text"), "x");
    CHECK_EQ(
        aalto2mod::describeTextWidget(api, bare.self()),
        std::string("text=\"x\" bounds=? text_size=?")
    );

    // Quotes, backslashes, newlines and unprintable bytes are escaped: a widget never
    // breaks the one-line-per-entry log.
    const char oddText[7] = {'a', '"', '\\', '\n', '\x01', 'b', '\0'};
    api.valueFromCString(&fakeProperty(odd.propertyTree(), "text"), oddText);
    CHECK_EQ(
        aalto2mod::describeTextWidget(api, odd.self()),
        std::string("text=\"a\\\"\\\\\\n\\x01b\" bounds=? text_size=?")
    );
}

TEST(describeParamWidget_names_the_param_its_bounds_and_its_size)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    aalto2mod::ml::clearFakeProperties();
    FakeWidget unison, modulator, bare;
    makeToggle(api, unison, "input-unison", {0.5f, 0.5f, 1.f, 1.f}, 0.1f);
    makeLabel(api, modulator, "MODULATOR", {0.4375f, 6.4975f, 0.5f, 0.125f});

    CHECK_EQ(
        aalto2mod::describeParamWidget(api, unison.self()),
        std::string("param=\"input-unison\" bounds=[0.5 0.5 1 1] size=0.1")
    );
    // A label has no param: nothing to report, and neither has no widget at all.
    CHECK_EQ(aalto2mod::describeParamWidget(api, modulator.self()), std::string(""));
    CHECK_EQ(aalto2mod::describeParamWidget(api, nullptr), std::string(""));

    // A param whose bounds or size cannot be read says so.
    api.valueFromCString(&fakeProperty(bare.propertyTree(), "param"), "osc/pitch");
    CHECK_EQ(
        aalto2mod::describeParamWidget(api, bare.self()),
        std::string("param=\"osc/pitch\" bounds=? size=?")
    );
}

// ---- the probe -------------------------------------------------------------------------------

TEST(logOscPanelGeometry_logs_the_rect_and_the_view_fields_without_the_dump)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    aalto2mod::ml::clearFakeProperties();
    // AALTO2MOD_UI_PROBE is not set when the flag is read: the widget dump stays off.
    unsetenv("AALTO2MOD_UI_PROBE");
    aalto2mod::readUiProbeFlag();

    // The two collections hold widgets that would be logged, dump or no dump.
    FakeWidget modulator, unison;
    makeLabel(api, modulator, "MODULATOR", {0.4375f, 6.4975f, 0.5f, 0.125f});
    makeToggle(api, unison, "input-unison", {0.5f, 0.5f, 1.f, 1.f}, 0.1f);
    FakeCollection labels({{-1, -1}});
    FakeCollection toggles({{-1, -1}});
    labels.setWidget(0, modulator.self());
    toggles.setWidget(0, unison.self());
    FakeView view(toggles.collection(), labels.collection());
    view.setGeometry(0.46f, 0.424f, 0.125f, 0.5f, 0.125f, 0.f, 0.06f);
    const FakeRect rect(0.f, 4.5f, 3.f, 2.5f);

    Lines lines;
    aalto2mod::logOscPanelGeometry(api, view.self(), rect.self(), lines.sink());

    CHECK_EQ(
        joined(lines.lines()),
        std::string(
            "osc-ui section: x=0 y=4.5 w=3 h=2.5 cells\n"
            "osc-ui view: toggleBoundsW=0.46 toggleBoundsH=0.424 toggleSize=0.125 "
            "labelW=0.5 "
            "labelH=0.125 labelOffsetX=0 labelOffsetY=0.06\n"
        )
    );
}

TEST(logOscPanelGeometry_dumps_both_collections_when_the_ui_probe_is_on)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    aalto2mod::ml::clearFakeProperties();
    setenv("AALTO2MOD_UI_PROBE", "1", 1);
    aalto2mod::readUiProbeFlag();

    // The labels: an SVG image without a text between the two labels in key order.
    FakeWidget image, modulator, carrier, unison;
    makeLabel(api, modulator, "MODULATOR", {0.4375f, 6.4975f, 0.5f, 0.125f});
    makeLabel(api, carrier, "CARRIER", {2.0625f, 6.4975f, 0.5f, 0.125f});
    makeToggle(api, unison, "input-unison", {0.5f, 0.5f, 1.f, 1.f}, 0.1f);
    FakeCollection labels({{-1, -1}, {0, 2}, {-1, -1}});
    FakeCollection toggles({{-1, -1}});
    labels.setWidget(0, image.self());
    labels.setWidget(1, modulator.self());
    labels.setWidget(2, carrier.self());
    toggles.setWidget(0, unison.self());
    FakeView view(toggles.collection(), labels.collection());
    view.setGeometry(0.46f, 0.424f, 0.125f, 0.5f, 0.125f, 0.f, 0.06f);
    const FakeRect rect(0.f, 4.5f, 3.f, 2.5f);

    Lines lines;
    aalto2mod::logOscPanelGeometry(api, view.self(), rect.self(), lines.sink());

    CHECK_EQ(
        joined(lines.lines()),
        std::string(
            "osc-ui section: x=0 y=4.5 w=3 h=2.5 cells\n"
            "osc-ui view: toggleBoundsW=0.46 toggleBoundsH=0.424 toggleSize=0.125 "
            "labelW=0.5 "
            "labelH=0.125 labelOffsetX=0 labelOffsetY=0.06\n"
            "osc-ui collection 0x218 widget 0: text=\"MODULATOR\" "
            "bounds=[0.4375 6.4975 0.5 0.125] text_size=0.125\n"
            "osc-ui collection 0x218 widget 1: text=\"CARRIER\" "
            "bounds=[2.0625 6.4975 0.5 0.125] text_size=0.125\n"
            "osc-ui collection 0x218: 2 widgets with a text; nodes walked 3, "
            "tree size 3, end node reached\n"
            "osc-ui collection 0x210 widget 0: param=\"input-unison\" "
            "bounds=[0.5 0.5 1 1] size=0.1\n"
            "osc-ui collection 0x210: 1 widgets with a param; nodes walked 1, "
            "tree size 1, end node reached\n"
        )
    );

    // The tests that follow expect the dump to be off.
    unsetenv("AALTO2MOD_UI_PROBE");
    aalto2mod::readUiProbeFlag();
}

TEST(logOscPanelGeometry_says_when_a_walk_stopped_at_the_node_bound_before_the_end_node)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    aalto2mod::ml::clearFakeProperties();
    setenv("AALTO2MOD_UI_PROBE", "1", 1);
    aalto2mod::readUiProbeFlag();

    // A label chain of three nodes, a, b and c, that claims only two. The walk visits a,
    // which has no text and is stepped over, and b, whose widget is written; the bound
    // stops it before c, so CARRIER is never written, and before the end node. The
    // toggle collection is a single complete node with nothing to report.
    FakeWidget modulator, carrier;
    makeLabel(api, modulator, "MODULATOR", {0.4375f, 6.4975f, 0.5f, 0.125f});
    makeLabel(api, carrier, "CARRIER", {2.0625f, 6.4975f, 0.5f, 0.125f});
    FakeCollection labels({{-1, 1}, {-1, 2}, {-1, -1}});
    labels.setWidget(0, nullptr);
    labels.setWidget(1, modulator.self());
    labels.setWidget(2, carrier.self());
    labels.claimSize(2);
    FakeCollection toggles({{-1, -1}});
    FakeView view(toggles.collection(), labels.collection());
    view.setGeometry(0.46f, 0.424f, 0.125f, 0.5f, 0.125f, 0.f, 0.06f);
    const FakeRect rect(0.f, 4.5f, 3.f, 2.5f);

    Lines lines;
    aalto2mod::logOscPanelGeometry(api, view.self(), rect.self(), lines.sink());

    CHECK_EQ(
        joined(lines.lines()),
        std::string(
            "osc-ui section: x=0 y=4.5 w=3 h=2.5 cells\n"
            "osc-ui view: toggleBoundsW=0.46 toggleBoundsH=0.424 toggleSize=0.125 "
            "labelW=0.5 "
            "labelH=0.125 labelOffsetX=0 labelOffsetY=0.06\n"
            "osc-ui collection 0x218 widget 0: text=\"MODULATOR\" "
            "bounds=[0.4375 6.4975 0.5 0.125] text_size=0.125\n"
            "osc-ui collection 0x218: 1 widgets with a text; nodes walked 2, "
            "tree size 2, stopped at node bound, end node not reached\n"
            "osc-ui collection 0x210: 0 widgets with a param; nodes walked 1, "
            "tree size 1, end node reached\n"
        )
    );

    // The tests that follow expect the dump to be off.
    unsetenv("AALTO2MOD_UI_PROBE");
    aalto2mod::readUiProbeFlag();
}

TEST(logOscPanelGeometry_says_when_a_walk_stopped_on_a_null_link)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    aalto2mod::ml::clearFakeProperties();
    setenv("AALTO2MOD_UI_PROBE", "1", 1);
    aalto2mod::readUiProbeFlag();

    // A malformed label tree: two nodes whose root hangs under nobody, so the walk climbs
    // from the second node to a null parent instead of the end node. Both nodes are
    // walked and the tree claims two nodes; node a has no text and is stepped over, node
    // b's widget is written, and the count line names the null link, not the node bound.
    // The toggle collection is a single complete node with nothing to report.
    FakeWidget modulator;
    makeLabel(api, modulator, "MODULATOR", {0.4375f, 6.4975f, 0.5f, 0.125f});
    FakeCollection labels({{-1, 1}, {-1, -1}});
    labels.setParent(0, nullptr);
    labels.setWidget(0, nullptr);
    labels.setWidget(1, modulator.self());
    FakeCollection toggles({{-1, -1}});
    FakeView view(toggles.collection(), labels.collection());
    view.setGeometry(0.46f, 0.424f, 0.125f, 0.5f, 0.125f, 0.f, 0.06f);
    const FakeRect rect(0.f, 4.5f, 3.f, 2.5f);

    Lines lines;
    aalto2mod::logOscPanelGeometry(api, view.self(), rect.self(), lines.sink());

    CHECK_EQ(
        joined(lines.lines()),
        std::string(
            "osc-ui section: x=0 y=4.5 w=3 h=2.5 cells\n"
            "osc-ui view: toggleBoundsW=0.46 toggleBoundsH=0.424 toggleSize=0.125 "
            "labelW=0.5 "
            "labelH=0.125 labelOffsetX=0 labelOffsetY=0.06\n"
            "osc-ui collection 0x218 widget 0: text=\"MODULATOR\" "
            "bounds=[0.4375 6.4975 0.5 0.125] text_size=0.125\n"
            "osc-ui collection 0x218: 1 widgets with a text; nodes walked 2, "
            "tree size 2, stopped at null link, end node not reached\n"
            "osc-ui collection 0x210: 0 widgets with a param; nodes walked 1, "
            "tree size 1, end node reached\n"
        )
    );

    // The tests that follow expect the dump to be off.
    unsetenv("AALTO2MOD_UI_PROBE");
    aalto2mod::readUiProbeFlag();
}

// ---- the five properties of a toggle ----------------------------------------------------------

using aalto2mod::ml::ValueSnapshot;

// True when a copied-out Value is a float, or a float list, with exactly these floats.
bool holdsFloats(const ValueSnapshot& held, std::initializer_list<float> floats)
{
    const bool rightType = floats.size() == 1 ? held.type == aalto2mod::ml::kFloat
                                              : held.type == aalto2mod::ml::kFloatArray;
    if (!rightType || held.floats.size() != floats.size()) {
        return false;
    }
    for (size_t i = 0; i < held.floats.size(); ++i) {
        if (std::fabs(held.floats[i] - floats.begin()[i]) > 1e-6) {
            return false;
        }
    }
    return true;
}

// True when a copied-out Value is a text with exactly this text.
bool holdsText(const ValueSnapshot& held, const char* text)
{
    return held.type == aalto2mod::ml::kText && held.text == text;
}

// True when a Path is the one-segment path of `text`.
bool isPath(const aalto2mod::ml::Path& path, const char* text)
{
    const aalto2mod::ml::Path expected = aalto2mod::ml::makePath(text);
    return path.size == expected.size && path.copy == expected.copy &&
           std::memcmp(path.elements, expected.elements, sizeof path.elements) == 0;
}

TEST(makeToggleValues_builds_the_stock_properties_into_the_callers_storage)
{
    using namespace aalto2mod::ml;
    const Api api = fakeApi();
    // The click rectangle and the square's side of the first toggle in the oscillator
    // section, in cells.
    const aalto2mod::Rect bounds{1.055f, 6.465f, 0.29f, 0.28f};
    std::array<NamedValue, aalto2mod::kToggleValueCount> values{};

    aalto2mod::makeToggleValues(
        api, values, bounds, 0.1f, "osc_carrier_color", "osc_carrier_indicator_color", "osc/fm"
    );

    // The five properties, in the order makeInputWidgets gives its unison toggle
    // (0x5bed0–0x5bfe4).
    CHECK(isPath(values[0].name, "bounds"));
    CHECK(isPath(values[1].name, "size"));
    CHECK(isPath(values[2].name, "color"));
    CHECK(isPath(values[3].name, "indicator"));
    CHECK(isPath(values[4].name, "param"));

    // bounds is the float list x, y, w, h; size is a float; the rest are texts.
    CHECK(holdsFloats(snapshot(values[0].value), {1.055f, 6.465f, 0.29f, 0.28f}));
    CHECK(holdsFloats(snapshot(values[1].value), {0.1f}));
    CHECK(holdsText(snapshot(values[2].value), "osc_carrier_color"));
    CHECK(holdsText(snapshot(values[3].value), "osc_carrier_indicator_color"));
    CHECK(holdsText(snapshot(values[4].value), "osc/fm"));

    // Each value lives in the storage it was built in: an inline Value's dataPtr is the
    // Value itself, so a copy of one would point at the original.
    for (const NamedValue& entry : values) {
        CHECK(entry.value.dataPtr == &entry.value);
    }

    // The caller destroys them through the object that holds them.
    for (size_t k = values.size(); k-- > 0;) {
        api.valueDtor(&values[k].value);
    }
}

// ---- adding the toggles to the panel ----------------------------------------------------------

// The three toggles from left to right: the name of each widget, the text of its label
// and the parameter it is bound to.
constexpr const char* kWidgetNames[3] = {"osc-am", "osc-timbre-mod", "osc-fm"};
constexpr const char* kLabelTexts[3] = {"am", "timbre", "fm"};
constexpr const char* kParamNames[3] = {"osc/am", "osc/timbre_mod", "osc/fm"};

// The toggle lines for the oscillator section at (0, 4.5), one per toggle, with the
// bounds each was given and its parameter.
std::string toggleLines()
{
    return "toggle osc-am bounds=[1.055 6.465 0.29 0.28] param=osc/am\n"
           "toggle osc-timbre-mod bounds=[1.355 6.465 0.29 0.28] param=osc/timbre_mod\n"
           "toggle osc-fm bounds=[1.655 6.465 0.29 0.28] param=osc/fm\n";
}

TEST(addOscToggles_adds_three_toggles_and_their_labels_to_the_panel)
{
    using namespace aalto2mod::ml;
    const Api api = fakeApi();
    clearFakeCalls();
    FakeCollection toggles({{-1, -1}});
    FakeCollection labels({{-1, -1}});
    FakeView view(toggles.collection(), labels.collection());
    const FakeRect rect(0.f, 4.5f, 3.f, 2.5f); // the oscillator section
    Lines lines;

    aalto2mod::addOscToggles(api, view.view(), rect.self(), lines.sink());

    // One call to add_unique per toggle, each on the collection every control with a
    // parameter goes to and each named by its widget's name, with the five properties.
    CHECK_EQ(fakeToggleCalls().size(), size_t{3});
    for (size_t i = 0; i < 3; ++i) {
        const ToggleCall& call = fakeToggleCalls()[i];
        CHECK(call.collection == view.collectionAt(0x210));
        CHECK(isPath(call.name, kWidgetNames[i]));
        CHECK_EQ(call.count, size_t{5});
        CHECK_EQ(call.values.size(), size_t{5});

        CHECK(isPath(call.values[0].name, "bounds"));
        // The click rectangle, moved into the section at y 4.5.
        CHECK(holdsFloats(call.values[0].value, {1.055f + 0.3f * float(i), 6.465f, 0.29f, 0.28f}));
        CHECK(isPath(call.values[1].name, "size"));
        // The side of the square: 0.10, not the stock 0.125.
        CHECK(holdsFloats(call.values[1].value, {0.1f}));
        CHECK(isPath(call.values[2].name, "color"));
        CHECK(holdsText(call.values[2].value, "osc_carrier_color"));
        CHECK(isPath(call.values[3].name, "indicator"));
        CHECK(holdsText(call.values[3].value, "osc_carrier_indicator_color"));
        CHECK(isPath(call.values[4].name, "param"));
        CHECK(holdsText(call.values[4].value, kParamNames[i]));
    }

    // One caption per toggle through the plugin's own function: on the toggle's x, asked
    // for 0.06 above where the centre of its bounds belongs, and with no colour path, so
    // that the view's NameMaker names it like the stock ones.
    CHECK_EQ(fakeLabelCalls().size(), size_t{3});
    for (size_t i = 0; i < 3; ++i) {
        const LabelCall& call = fakeLabelCalls()[i];
        CHECK(call.view == view.view());
        CHECK_EQ(call.text, std::string(kLabelTexts[i]));
        // The float argument is the size the ABI takes, though this build's
        // addControlLabel ignores it and loads a label's text size from the view. It is
        // the fixed requested 0.125, the text size of MODULATOR and CARRIER.
        CHECK_NEAR(call.size, 0.125f, 1e-6f);
        CHECK_NEAR(call.x, 1.2f + 0.3f * float(i), 1e-6f);
        CHECK_NEAR(call.y, 4.5f + 1.97f - 0.06f, 1e-6f);
        // The ml::Vec2 the plugin expects: __ZTVN2ml4Vec2E + 0x10 in its vptr — unslid,
        // no plugin being loaded here — and zero in the eight bytes addControlLabel
        // does not read.
        CHECK_EQ(call.vptr, reinterpret_cast<const void*>(uintptr_t{0x486e58}));
        CHECK_EQ(call.tail, uint64_t{0});
        CHECK(!call.hasColor);
    }

    // Every Value is destroyed once, through the object that holds it — the one whose
    // dataPtr named it — and last to first as at the stock call site (0x5bfe8–0x5c01c):
    // param, indicator, color, size, bounds, one toggle at a time.
    CHECK_EQ(fakeDestroyedValues().size(), size_t{15});
    for (size_t i = 0; i < fakeToggleCalls().size(); ++i) {
        const ToggleCall& call = fakeToggleCalls()[i];
        for (size_t k = 0; k < 5; ++k) {
            CHECK(fakeDestroyedValues()[i * 5 + k] == call.values[4 - k].holder);
        }
    }

    // One line per toggle, with the bounds it was given and its parameter.
    CHECK_EQ(joined(lines.lines()), toggleLines());
}

TEST(addOscToggles_places_everything_from_the_top_left_corner_of_the_section)
{
    using namespace aalto2mod::ml;
    const Api api = fakeApi();
    clearFakeCalls();
    FakeCollection toggles({{-1, -1}});
    FakeCollection labels({{-1, -1}});
    FakeView view(toggles.collection(), labels.collection());
    // Not where the plugin puts the oscillator: so that a missing origin shows.
    const FakeRect rect(2.f, 1.f, 3.f, 2.5f);
    Lines lines;

    aalto2mod::addOscToggles(api, view.view(), rect.self(), lines.sink());

    // The first toggle's rectangle and caption point, both moved by the section's origin.
    CHECK_EQ(fakeToggleCalls().size(), size_t{3});
    CHECK(holdsFloats(fakeToggleCalls()[0].values[0].value, {3.055f, 2.965f, 0.29f, 0.28f}));
    CHECK_EQ(fakeLabelCalls().size(), size_t{3});
    CHECK_NEAR(fakeLabelCalls()[0].x, 3.2f, 1e-6f);
    CHECK_NEAR(fakeLabelCalls()[0].y, 1.f + 1.97f - 0.06f, 1e-6f);
    CHECK_EQ(
        lines.lines().front(), std::string(
                                   "toggle osc-am bounds=[3.055 2.965 0.29 0.28] "
                                   "param=osc/am"
                               )
    );
}

TEST(addOscToggles_adds_nothing_to_a_view_without_widget_collections)
{
    using namespace aalto2mod::ml;
    const Api api = fakeApi();
    clearFakeCalls();
    // The word at view + 8, the object that owns the collections, is null.
    alignas(8) unsigned char bareView[16] = {};
    const FakeRect rect(0.f, 4.5f, 3.f, 2.5f);
    Lines lines;

    aalto2mod::addOscToggles(api, bareView, rect.self(), lines.sink());

    CHECK(fakeToggleCalls().empty());
    CHECK(fakeLabelCalls().empty());
    CHECK(fakeDestroyedValues().empty());
    CHECK_EQ(joined(lines.lines()), std::string("toggle: the view holds no widget collections\n"));
}

// ---- the layout of the three toggles ---------------------------------------------------------

// Checks a rectangle edge by edge.
void checkRect(const aalto2mod::Rect& rect, float x, float y, float w, float h)
{
    CHECK_NEAR(rect.x, x, 1e-6f);
    CHECK_NEAR(rect.y, y, 1e-6f);
    CHECK_NEAR(rect.w, w, 1e-6f);
    CHECK_NEAR(rect.h, h, 1e-6f);
}

TEST(toggleRect_is_centred_on_the_toggle_and_holds_its_square)
{
    using aalto2mod::OscToggleLayout;
    // Round numbers: squares of 0.125 with their centre on y 2.1, click rectangles 0.3 by
    // 0.24 around them, captions above.
    const OscToggleLayout even{{1., 2., 3.}, 1.9, 2.1, 0.125, 0.3, 0.24};

    // Each rectangle is centred on its square's centre, y 1.98 to 2.22, and on the
    // toggle's x.
    checkRect(aalto2mod::toggleRect(even, 0), 0.85f, 1.98f, 0.3f, 0.24f);
    checkRect(aalto2mod::toggleRect(even, 1), 1.85f, 1.98f, 0.3f, 0.24f);
    checkRect(aalto2mod::toggleRect(even, 2), 2.85f, 1.98f, 0.3f, 0.24f);

    // The caption does not determine the rectangle's geometry: moving it to the other
    // side of the square moves nothing. (The rectangle's hit area still covers the
    // caption as that is laid out; see the layout test below.) The caption's requested
    // text size is fixed in addOscToggles, not a field of the layout.
    OscToggleLayout captionMoved = even;
    captionMoved.labelY = 2.7;
    checkRect(aalto2mod::toggleRect(captionMoved, 1), 1.85f, 1.98f, 0.3f, 0.24f);

    // An edge comes out as the decimal it is computed from, rounded once — the section's
    // origin included, where one is given.
    const OscToggleLayout placed{{1.2, 1.5, 1.8}, 1.97, 2.105, 0.1, 0.29, 0.28};
    checkRect(aalto2mod::toggleRect(placed, 0), 1.055f, 1.965f, 0.29f, 0.28f);
    checkRect(aalto2mod::toggleRect(placed, 0, 2., 1.), 3.055f, 2.965f, 0.29f, 0.28f);
}

TEST(kOscToggleLayout_fits_caption_and_square_between_the_bracket_line_and_the_title)
{
    using aalto2mod::kOscToggleLayout;
    const double squareHalf = kOscToggleLayout.toggleSize / 2;
    // What a capture of the editor measured, in cells from the top of the oscillator
    // section: the bracket line at y 1.931; the bounds of the two flanking dials ending
    // at 1.962 and of the mod index dial at 1.837; the capitals of MODULATOR and CARRIER
    // from 2.056 to 2.1375; the text of the title starting at 2.294.
    const double bracketLine = 1.931;
    const double flankingDialsBottom = 1.962;
    const double indexDialBottom = 1.837;
    const double capitalsTop = 2.056;
    const double capitalsBottom = 2.1375;
    const double titleTextTop = 2.294;
    // And how the plugin draws what it is given: the centre of a square 0.04 to 0.056
    // cells below the centre of its click rectangle, 0.05 taken; the lower-case body of a
    // caption — 0.0625 tall, its ascenders reaching 0.02 higher — 0.04 to 0.05 below the
    // centre of its bounds, 0.045 taken.
    const double squareOffset = 0.05;
    const double captionOffset = 0.045;
    const double captionBody = 0.0625;
    const double ascender = 0.02;

    // Three toggles 0.3 cells apart, between MODULATOR and CARRIER; the caption in the
    // stock text size, the square smaller than the stock one.
    CHECK_NEAR(kOscToggleLayout.centerX[0], 1.2, 1e-9);
    CHECK_NEAR(kOscToggleLayout.centerX[1], 1.5, 1e-9);
    CHECK_NEAR(kOscToggleLayout.centerX[2], 1.8, 1e-9);
    CHECK_NEAR(kOscToggleLayout.labelY, 1.97, 1e-9);
    CHECK_NEAR(kOscToggleLayout.toggleY, 2.105, 1e-9);
    CHECK_NEAR(kOscToggleLayout.toggleSize, 0.1, 1e-9);
    CHECK_NEAR(kOscToggleLayout.clickW, 0.29, 1e-9);
    CHECK_NEAR(kOscToggleLayout.clickH, 0.28, 1e-9);

    // As drawn, the stock order holds over the whole measured range of the two offsets:
    // the caption's ascenders start below the bracket line, its body ends above the
    // square, and the square ends above the text of the title.
    for (double squareDrawn : {0.04, 0.05, 0.056}) {
        for (double captionDrawn : {0.04, 0.045, 0.05}) {
            const double ascenderTop =
                kOscToggleLayout.labelY + captionDrawn - captionBody / 2 - ascender;
            const double captionBottom = kOscToggleLayout.labelY + captionDrawn + captionBody / 2;
            const double squareTop = kOscToggleLayout.toggleY + squareDrawn - squareHalf;
            const double squareBottom = kOscToggleLayout.toggleY + squareDrawn + squareHalf;
            CHECK(ascenderTop >= bracketLine);
            CHECK(captionBottom <= squareTop);
            CHECK(squareBottom <= titleTextTop);
        }
    }

    // With the offsets taken, the caption sits above the square, and the square's side is
    // the height of the capitals.
    const double captionTop = kOscToggleLayout.labelY + captionOffset - captionBody / 2;
    const double captionBottom = kOscToggleLayout.labelY + captionOffset + captionBody / 2;
    const double squareTop = kOscToggleLayout.toggleY + squareOffset - squareHalf;
    const double squareBottom = kOscToggleLayout.toggleY + squareOffset + squareHalf;
    CHECK(kOscToggleLayout.toggleSize >= capitalsBottom - capitalsTop);
    CHECK(captionBottom <= squareTop);

    // Every click rectangle lies below the bracket line and below the bounds of the dials
    // above and beside it, covers the caption's body and the square as drawn — its top
    // level with the caption's ascenders — and stops short of its neighbours'.
    for (int i = 0; i < 3; ++i) {
        const aalto2mod::Rect rect = aalto2mod::toggleRect(kOscToggleLayout, i);
        const double cx = kOscToggleLayout.centerX[i];
        CHECK(rect.y >= bracketLine);
        CHECK(rect.y >= flankingDialsBottom);
        CHECK(rect.y >= indexDialBottom);
        CHECK(rect.y <= captionTop && captionBottom <= rect.y + rect.h);
        CHECK(rect.y <= squareTop && squareBottom <= rect.y + rect.h);
        CHECK(rect.x <= cx - squareHalf && cx + squareHalf <= rect.x + rect.w);
        if (i > 0) {
            const aalto2mod::Rect left = aalto2mod::toggleRect(kOscToggleLayout, i - 1);
            CHECK(left.x + left.w <= rect.x);
        }
    }

    // By the widths the same capture measured — fm 1.135 to 1.26, am 1.42 to 1.56, timbre
    // 1.63 to 1.96 — the captions stay clear of one another, of MODULATOR, which ends at
    // 1.025, and of CARRIER, which starts at 2.08. Half of each caption's width, in the
    // order of the panel: am, timbre and fm.
    const double captionHalf[3] = {0.07, 0.165, 0.0625};
    for (int i = 0; i < 3; ++i) {
        const double left = kOscToggleLayout.centerX[i] - captionHalf[i];
        const double right = kOscToggleLayout.centerX[i] + captionHalf[i];
        CHECK(left >= 1.025);
        CHECK(right <= 2.08);
        if (i > 0) {
            CHECK(left >= kOscToggleLayout.centerX[i - 1] + captionHalf[i - 1]);
        }
    }
}

// ---- the hook's two steps ---------------------------------------------------------------------

// The probe's two lines for the oscillator section at (0, 4.5), with the view's floats
// as the editor has them.
std::string probeLines()
{
    return "osc-ui section: x=0 y=4.5 w=3 h=2.5 cells\n"
           "osc-ui view: toggleBoundsW=0.46 toggleBoundsH=0.424 toggleSize=0.125 labelW=0.5 "
           "labelH=0.125 labelOffsetX=0 labelOffsetY=0.06\n";
}

// The oscillator section and a view with the plugin's floats and two collections, as
// the hook finds them.
class FakePanel {
public:
    FakePanel() : view_(toggles_.collection(), labels_.collection())
    {
        view_.setGeometry(0.46f, 0.424f, 0.125f, 0.5f, 0.125f, 0.f, 0.06f);
    }
    void* view()
    {
        return view_.view();
    }
    const void* rect() const
    {
        return rect_.self();
    }

private:
    FakeCollection toggles_{{-1, -1}};
    FakeCollection labels_{{-1, -1}};
    FakeView view_;
    const FakeRect rect_{0.f, 4.5f, 3.f, 2.5f};
};

TEST(logOscPanelAndAddToggles_logs_the_panel_then_adds_the_toggles)
{
    using namespace aalto2mod::ml;
    // AALTO2MOD_UI_PROBE is not set when the flag is read: the widget dump stays off.
    unsetenv("AALTO2MOD_UI_PROBE");
    aalto2mod::readUiProbeFlag();
    FakePanel panel;
    Lines lines;

    aalto2mod::logOscPanelAndAddToggles(fakeApi(), panel.view(), panel.rect(), lines.sink());

    // The probe's two lines, then one per toggle, and nothing about a failure.
    CHECK_EQ(joined(lines.lines()), probeLines() + toggleLines());
}

TEST(logOscPanelAndAddToggles_names_the_step_that_failed_and_still_runs_the_other)
{
    using namespace aalto2mod::ml;
    FakePanel panel;

    // The plugin throws while a toggle is added. The probe's lines are all there, one
    // line names the step that failed, and the probe is not blamed for it.
    Api api = fakeApi();
    api.addUniqueToggle = [](void*, Path, std::initializer_list<NamedValue>) {
        throw std::runtime_error("the plugin could not add the toggle");
    };
    Lines lines;
    aalto2mod::logOscPanelAndAddToggles(api, panel.view(), panel.rect(), lines.sink());
    CHECK_EQ(
        joined(lines.lines()),
        probeLines() + "onOscWidgets: failed to add the FM, AM and timbre toggles\n"
    );

    // The probe throws while it dumps the widgets, the UI probe being on. Its own line
    // says so, and the toggles are still added.
    setenv("AALTO2MOD_UI_PROBE", "1", 1);
    aalto2mod::readUiProbeFlag();
    Api throwingLookup = fakeApi();
    throwingLookup.treeValueAt = [](const void*, Path) -> const Value* {
        throw std::runtime_error("the plugin could not read the widget");
    };
    clearFakeCalls();
    Lines dump;
    aalto2mod::logOscPanelAndAddToggles(throwingLookup, panel.view(), panel.rect(), dump.sink());
    CHECK_EQ(
        joined(dump.lines()), probeLines() +
                                  "onOscWidgets: failed to read the oscillator panel's "
                                  "geometry\n" +
                                  toggleLines()
    );
    CHECK_EQ(fakeToggleCalls().size(), size_t{3});

    // The tests that follow expect the dump to be off.
    unsetenv("AALTO2MOD_UI_PROBE");
    aalto2mod::readUiProbeFlag();
}
