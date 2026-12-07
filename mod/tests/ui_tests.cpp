#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "fake_api.hpp"
#include "ui.hpp"
#include "ui_layout.hpp"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

// The plugin's memory is faked below in byte buffers, and their offsets are written
// out here on purpose instead of being taken from aalto_build.hpp: these tests are only
// worth something if they can disagree with the address table.
namespace {

using aalto2mod::ml::fakeProperty;
using aalto2mod::ml::Value;

// Writes `value` to `buffer` at `offset`.
template <class T>
void put(unsigned char* buffer, size_t offset, const T& value) {
  std::memcpy(buffer + offset, &value, sizeof value);
}

// The plugin's 24-byte ml::Rect as makeOscWidgets receives it: eight bytes of vptr,
// then x, y, w and h.
class FakeRect {
 public:
  FakeRect(float x, float y, float w, float h) {
    put(bytes_, 0, uint64_t{0x486e98});  // the vptr; the probe has no business reading it
    put(bytes_, 8, x);
    put(bytes_, 12, y);
    put(bytes_, 16, w);
    put(bytes_, 20, h);
  }
  const void* self() const { return bytes_; }

 private:
  unsigned char bytes_[24] = {};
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

  explicit FakeCollection(std::initializer_list<Children> children) {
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

  const void* collection() const { return collection_; }

  // Points the widget of the node with key `key` elsewhere, or nowhere.
  void setWidget(size_t key, const void* widget) { put(node(key), 0x40, widget); }

  // Claims `size` nodes, whatever the tree really holds.
  void claimSize(uint64_t size) { put(tree_, 0x10, size); }

 private:
  static inline char kEndSentinel = '!';

  unsigned char* node(size_t key) { return nodes_[key]; }

  // Child `child` of node `key` in the slot at `offset`, unless it is -1.
  void link(size_t key, size_t offset, int child) {
    if (child >= 0) {
      const size_t below = static_cast<size_t>(child);
      put(node(key), offset, static_cast<const void*>(node(below)));
      put(node(below), 0x10, static_cast<const void*>(node(key)));
    }
  }

  unsigned char collection_[8] = {};
  unsigned char tree_[8 + 0x48] = {};  // the first node, then the end node's room
  unsigned char nodes_[kMaxNodes][0x48] = {};
  char names_[kMaxNodes] = {};
};

// Seven keys a…g as a balanced tree: d is the root over b and f, and a, c, e and g are
// the leaves.
constexpr FakeCollection::Children kBalanced[7] = {
    {-1, -1}, {0, 2}, {-1, -1}, {1, 5}, {-1, -1}, {4, 6}, {-1, -1},
};

// Walks `collection` and returns the widgets it visited, by name and in order: a to g
// for the nodes' own widgets, ! for the end node's sentinel.
std::string walked(const void* collection, aalto2mod::WidgetWalk* result = nullptr) {
  std::string visited;
  const aalto2mod::WidgetWalk walk = aalto2mod::forEachWidget(
      collection, [&visited](const void* widget) {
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
  const void* self() const { return bytes_; }
  const void* propertyTree() const { return bytes_ + 8; }

 private:
  unsigned char bytes_[32] = {};
};

// Registers a label as addControlLabel makes one: a text, bounds and a text size.
void makeLabel(const aalto2mod::ml::Api& api, const FakeWidget& widget, const char* text,
               std::initializer_list<float> bounds) {
  api.valueFromCString(&fakeProperty(widget.propertyTree(), "text"), text);
  api.valueFromFloats(&fakeProperty(widget.propertyTree(), "bounds"), bounds);
  api.valueFromFloat(&fakeProperty(widget.propertyTree(), "text_size"), 0.125f);
}

// Registers a toggle as makeInputWidgets makes one: a param, bounds and a size.
void makeToggle(const aalto2mod::ml::Api& api, const FakeWidget& widget,
                const char* param, std::initializer_list<float> bounds, float size) {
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
  FakeView(const void* toggles, const void* labels) {
    const void* owner = owner_;
    put(view_, 8, owner);
    std::memcpy(owner_ + 0x210, toggles, 8);
    std::memcpy(owner_ + 0x218, labels, 8);
  }

  void setGeometry(float toggleBoundsW, float toggleBoundsH, float toggleSize,
                   float labelW, float labelH, float labelOffsetX, float labelOffsetY) {
    put(view_, 0x1020, toggleBoundsW);
    put(view_, 0x1024, toggleBoundsH);
    put(view_, 0x1028, toggleSize);
    put(view_, 0xe98, labelW);
    put(view_, 0xe9c, labelH);
    put(view_, 0xeb0, labelOffsetX);
    put(view_, 0xeb4, labelOffsetY);
  }

  const void* self() const { return view_; }

 private:
  static constexpr size_t kViewBytes = 0x102c;  // through the stock toggle size
  static constexpr size_t kOwnerBytes = 0x220;  // through the label collection
  unsigned char view_[kViewBytes] = {};
  unsigned char owner_[kOwnerBytes] = {};
};

// Collects the lines a probe writes, in the order it writes them.
class Lines {
 public:
  aalto2mod::LogSink sink() {
    return [this](const std::string& line) { lines_.push_back(line); };
  }
  const std::vector<std::string>& lines() const { return lines_; }

 private:
  std::vector<std::string> lines_;
};

// The lines as one text, a line each, so that a failing CHECK shows them.
std::string joined(const std::vector<std::string>& lines) {
  std::string text;
  for (const std::string& line : lines) {
    text += line;
    text += '\n';
  }
  return text;
}

}  // namespace

// ---- the rectangle of the section -----------------------------------------------------------

TEST(readSectionRect_reads_x_y_w_h_behind_the_rect_header) {
  // The oscillator section as makeWidgets hands it to makeOscWidgets.
  const FakeRect rect(0.f, 4.5f, 3.f, 2.5f);

  const aalto2mod::SectionRect section = aalto2mod::readSectionRect(rect.self());

  CHECK_EQ(section.x, 0.f);
  CHECK_EQ(section.y, 4.5f);
  CHECK_EQ(section.w, 3.f);
  CHECK_EQ(section.h, 2.5f);
}

// ---- the walk through a collection -----------------------------------------------------------

TEST(forEachWidget_visits_a_balanced_tree_in_key_order) {
  const FakeCollection tree({kBalanced[0], kBalanced[1], kBalanced[2], kBalanced[3],
                             kBalanced[4], kBalanced[5], kBalanced[6]});
  aalto2mod::WidgetWalk walk{99, 99};

  CHECK_EQ(walked(tree.collection(), &walk), std::string("abcdefg"));
  // Every node was stepped through, as many as the tree says it has.
  CHECK_EQ(walk.nodes, size_t{7});
  CHECK_EQ(walk.treeSize, uint64_t{7});
}

TEST(forEachWidget_walks_chains_and_a_single_node_up_to_the_end_node) {
  // Three keys in a chain of right children: the last one climbs two parents before it
  // finds a node that is not its parent's right child.
  const FakeCollection rightChain({{-1, 1}, {-1, 2}, {-1, -1}});
  // The same keys in a chain of left children under the last one: the first node is
  // the deepest leaf, and every step is one parent up.
  const FakeCollection leftChain({{-1, -1}, {0, -1}, {1, -1}});
  // One node: the root's parent is the end node at once.
  const FakeCollection single({{-1, -1}});
  aalto2mod::WidgetWalk walk{99, 99};

  CHECK_EQ(walked(rightChain.collection(), &walk), std::string("abc"));
  CHECK_EQ(walk.nodes, size_t{3});
  CHECK_EQ(walk.treeSize, uint64_t{3});
  CHECK_EQ(walked(leftChain.collection(), &walk), std::string("abc"));
  CHECK_EQ(walk.nodes, size_t{3});
  CHECK_EQ(walked(single.collection(), &walk), std::string("a"));
  CHECK_EQ(walk.nodes, size_t{1});
  // None of them handed out the end node's sentinel: it is not in any of the names.
}

TEST(forEachWidget_steps_over_a_node_whose_widget_pointer_is_null) {
  FakeCollection tree({kBalanced[0], kBalanced[1], kBalanced[2], kBalanced[3],
                       kBalanced[4], kBalanced[5], kBalanced[6]});
  // The root holds a name with several segments: no widget of its own, the widgets
  // are one level down.
  tree.setWidget(3, nullptr);
  aalto2mod::WidgetWalk walk{99, 99};

  CHECK_EQ(walked(tree.collection(), &walk), std::string("abcefg"));
  // The node without a widget is still stepped through: all seven are walked.
  CHECK_EQ(walk.nodes, size_t{7});
  CHECK_EQ(walk.treeSize, uint64_t{7});
}

TEST(forEachWidget_walks_nothing_when_nothing_was_ever_added) {
  // A collection is one word, the Tree*, and it is null until add_unique first runs.
  const void* noTree = nullptr;
  unsigned char emptyCollection[8] = {};
  put(emptyCollection, 0, noTree);
  // A tree that exists but holds no node: its first node is its end node.
  unsigned char emptyTree[0x20] = {};
  put(emptyTree, 0, static_cast<const void*>(emptyTree + 8));
  put(emptyTree + 8, 0, noTree);
  unsigned char collectionOfEmptyTree[8] = {};
  put(collectionOfEmptyTree, 0, static_cast<const void*>(emptyTree));
  aalto2mod::WidgetWalk walk{99, 99};

  CHECK_EQ(walked(emptyCollection, &walk), std::string(""));
  CHECK_EQ(walk.nodes, size_t{0});
  CHECK_EQ(walk.treeSize, uint64_t{0});
  CHECK_EQ(walked(collectionOfEmptyTree, &walk), std::string(""));
  CHECK_EQ(walk.nodes, size_t{0});
}

TEST(forEachWidget_steps_no_further_than_the_node_count_the_tree_claims) {
  // A loop in a corrupted tree would never reach the end node. The node count bounds
  // the walk: here the chain has three nodes and the tree claims two.
  FakeCollection chain({{-1, 1}, {-1, 2}, {-1, -1}});
  chain.claimSize(2);
  aalto2mod::WidgetWalk walk{99, 99};

  CHECK_EQ(walked(chain.collection(), &walk), std::string("ab"));
  CHECK_EQ(walk.nodes, size_t{2});
  CHECK_EQ(walk.treeSize, uint64_t{2});
}

// ---- the properties of a widget --------------------------------------------------------------

TEST(widgetProperty_is_undefined_for_a_property_the_widget_lacks) {
  const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
  aalto2mod::ml::clearFakeProperties();
  const FakeWidget image;  // an SVG image: no text, no bounds worth logging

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

TEST(widgetFloats_reads_a_four_float_bounds_and_a_single_float) {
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

TEST(widgetText_reads_through_dataPtr_and_no_further_than_the_byte_count) {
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

TEST(describeTextWidget_names_the_text_its_bounds_and_its_text_size) {
  const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
  aalto2mod::ml::clearFakeProperties();
  FakeWidget modulator, image, bare, odd;
  makeLabel(api, modulator, "MODULATOR", {0.4375f, 6.4975f, 0.5f, 0.125f});
  api.valueFromCString(&fakeProperty(image.propertyTree(), "file"), "osc.svg");

  CHECK_EQ(aalto2mod::describeTextWidget(api, modulator.self()),
           std::string("text=\"MODULATOR\" bounds=[0.4375 6.4975 0.5 0.125] text_size=0.125"));
  // A widget without a text has nothing to report, and neither has no widget at all.
  CHECK_EQ(aalto2mod::describeTextWidget(api, image.self()), std::string(""));
  CHECK_EQ(aalto2mod::describeTextWidget(api, nullptr), std::string(""));

  // A text whose bounds or size cannot be read says so instead of inventing numbers.
  api.valueFromCString(&fakeProperty(bare.propertyTree(), "text"), "x");
  CHECK_EQ(aalto2mod::describeTextWidget(api, bare.self()),
           std::string("text=\"x\" bounds=? text_size=?"));

  // Quotes, backslashes, newlines and unprintable bytes are escaped: a widget never
  // breaks the one-line-per-entry log.
  const char oddText[7] = {'a', '"', '\\', '\n', '\x01', 'b', '\0'};
  api.valueFromCString(&fakeProperty(odd.propertyTree(), "text"), oddText);
  CHECK_EQ(aalto2mod::describeTextWidget(api, odd.self()),
           std::string("text=\"a\\\"\\\\\\n\\x01b\" bounds=? text_size=?"));
}

TEST(describeParamWidget_names_the_param_its_bounds_and_its_size) {
  const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
  aalto2mod::ml::clearFakeProperties();
  FakeWidget unison, modulator, bare;
  makeToggle(api, unison, "input-unison", {0.5f, 0.5f, 1.f, 1.f}, 0.1f);
  makeLabel(api, modulator, "MODULATOR", {0.4375f, 6.4975f, 0.5f, 0.125f});

  CHECK_EQ(aalto2mod::describeParamWidget(api, unison.self()),
           std::string("param=\"input-unison\" bounds=[0.5 0.5 1 1] size=0.1"));
  // A label has no param: nothing to report, and neither has no widget at all.
  CHECK_EQ(aalto2mod::describeParamWidget(api, modulator.self()), std::string(""));
  CHECK_EQ(aalto2mod::describeParamWidget(api, nullptr), std::string(""));

  // A param whose bounds or size cannot be read says so.
  api.valueFromCString(&fakeProperty(bare.propertyTree(), "param"), "osc/pitch");
  CHECK_EQ(aalto2mod::describeParamWidget(api, bare.self()),
           std::string("param=\"osc/pitch\" bounds=? size=?"));
}

// ---- the probe -------------------------------------------------------------------------------

TEST(logOscPanelGeometry_logs_the_rect_and_the_view_fields_without_the_dump) {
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

  CHECK_EQ(joined(lines.lines()),
           std::string("osc-ui section: x=0 y=4.5 w=3 h=2.5 cells\n"
                       "osc-ui view: toggleBoundsW=0.46 toggleBoundsH=0.424 toggleSize=0.125 "
                       "labelW=0.5 "
                       "labelH=0.125 labelOffsetX=0 labelOffsetY=0.06\n"));
}

TEST(logOscPanelGeometry_dumps_both_collections_when_the_ui_probe_is_on) {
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

  CHECK_EQ(joined(lines.lines()),
           std::string("osc-ui section: x=0 y=4.5 w=3 h=2.5 cells\n"
                       "osc-ui view: toggleBoundsW=0.46 toggleBoundsH=0.424 toggleSize=0.125 "
                       "labelW=0.5 "
                       "labelH=0.125 labelOffsetX=0 labelOffsetY=0.06\n"
                       "osc-ui collection 0x218 widget 0: text=\"MODULATOR\" "
                       "bounds=[0.4375 6.4975 0.5 0.125] text_size=0.125\n"
                       "osc-ui collection 0x218 widget 1: text=\"CARRIER\" "
                       "bounds=[2.0625 6.4975 0.5 0.125] text_size=0.125\n"
                       "osc-ui collection 0x218: 2 widgets with a text; nodes walked 3, "
                       "tree size 3\n"
                       "osc-ui collection 0x210 widget 0: param=\"input-unison\" "
                       "bounds=[0.5 0.5 1 1] size=0.1\n"
                       "osc-ui collection 0x210: 1 widgets with a param; nodes walked 1, "
                       "tree size 1\n"));

  // The tests that follow expect the dump to be off.
  unsetenv("AALTO2MOD_UI_PROBE");
  aalto2mod::readUiProbeFlag();
}

// ---- the layout of the three toggles ---------------------------------------------------------

TEST(kOscToggleLayout_is_derived_from_the_two_labels) {
  using aalto2mod::kOscToggleLayout;
  // The bounds the probe measured for the two labels, in cells (docs/ui-geometry.md).
  const float modulatorRight = 0.4375f + 0.5f;
  const float modulatorY = 6.4975f;
  const float modulatorH = 0.125f;
  const float carrierLeft = 2.0625f;

  // The row is the vertical centre of the MODULATOR label, and the labels of the
  // toggles are set in the size of the two labels.
  CHECK_NEAR(kOscToggleLayout.rowCenterY, modulatorY + modulatorH / 2, 1e-6f);
  CHECK_NEAR(kOscToggleLayout.labelTextSize, 0.125f, 1e-6f);

  // The three centres cut the strip between the two labels into four equal parts.
  const float strip = carrierLeft - modulatorRight;
  for (int i = 0; i < 3; ++i) {
    CHECK_NEAR(kOscToggleLayout.centerX[i], modulatorRight + strip * float(i + 1) / 4.f,
               1e-6f);
  }
  CHECK_NEAR(kOscToggleLayout.toggleSize, 0.1f, 1e-6f);
}
