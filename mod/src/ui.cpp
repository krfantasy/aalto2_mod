#include "ui.hpp"

#include "aalto_build.hpp"
#include "log.hpp"
#include "ui_layout.hpp"

#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// What runs where AaltoSynthView::makeOscWidgets returns, once per plugin instance,
// after every stock widget of the oscillator panel exists (docs/ui-geometry.md).
//
// The probe logs the panel's geometry. It only reads. A walk through the plugin's
// widget tree has no place in a normal session, so that part runs only when
// AALTO2MOD_UI_PROBE is set; the section rectangle and the view's floats are always
// written.
//
// Then addOscToggles adds the three toggles of the mod parameters, FM, AM and timbre,
// each the way the stock code adds one of its own: a ToggleButton with the five
// properties of the stock toggles, and a TextLabel for its caption from the plugin's
// own addControlLabel.

namespace aalto2mod {
namespace {

// Every line of the probe starts with this, so that all of them can be told from the
// other lines in the log.
constexpr const char* kLogPrefix = "osc-ui";

// Set once by readUiProbeFlag, on the loading thread, and only read afterwards.
bool g_uiProbe = false;

// A float in its shortest spelling that reads back as the same float.
std::string show(float value)
{
    char text[64];
    const std::to_chars_result result = std::to_chars(text, text + sizeof text, value);
    return std::string(text, result.ptr);
}

// The pointer at `offset` of `base`.
const void* pointerAt(const void* base, uint32_t offset)
{
    const void* pointer;
    std::memcpy(&pointer, static_cast<const unsigned char*>(base) + offset, sizeof pointer);
    return pointer;
}

// The same, where what it points at is something the plugin will add to.
void* pointerAt(void* base, uint32_t offset)
{
    return const_cast<void*>(pointerAt(static_cast<const void*>(base), offset));
}

float floatAt(const void* base, uint32_t offset)
{
    float value;
    std::memcpy(&value, static_cast<const unsigned char*>(base) + offset, sizeof value);
    return value;
}

// A text for the log: printable ASCII as it is, every other byte escaped, so that a
// widget's text cannot break the log's one line per entry.
std::string quoted(const std::string& text)
{
    std::string out = "\"";
    for (const char byte : text) {
        const unsigned char c = static_cast<unsigned char>(byte);
        switch (byte) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (c < 0x20 || c > 0x7e) {
                    char escaped[5];
                    std::snprintf(escaped, sizeof escaped, "\\x%02x", unsigned{c});
                    out += escaped;
                }
                else {
                    out += byte;
                }
        }
    }
    return out + '"';
}

// [x y w h], or ? when the bounds could not be read.
std::string boundsText(const float (&bounds)[4], bool read)
{
    if (!read) {
        return "?";
    }
    return "[" + show(bounds[0]) + " " + show(bounds[1]) + " " + show(bounds[2]) + " " +
           show(bounds[3]) + "]";
}

// [x y w h] of a rectangle.
std::string rectText(const Rect& rect)
{
    return "[" + show(rect.x) + " " + show(rect.y) + " " + show(rect.w) + " " + show(rect.h) + "]";
}

// Walks the collection at `offset` from `owner` and writes one line per widget that
// `describe` has something to say about, then the count line. The offset is how the
// plugin's own code tells the two collections apart, so it names them in the log too.
// The count line ends by saying how the walk ended: at the tree's end node, stopped by
// its node bound, or stopped on a null link.
template <class Describe>
void dumpCollection(
    const ml::Api& api, const void* owner, uint32_t offset, const char* with, Describe describe,
    const LogSink& log
)
{
    const auto* collection = static_cast<const unsigned char*>(owner) + offset;
    char name[16];
    std::snprintf(name, sizeof name, "0x%x", offset);
    size_t written = 0;
    const WidgetWalk walk = forEachWidget(collection, [&](const void* widget) {
        const std::string line = describe(api, widget);
        if (!line.empty()) {
            log(std::string(kLogPrefix) + " collection " + name + " widget " +
                std::to_string(written) + ": " + line);
            ++written;
        }
    });
    const char* ending = ", end node reached";
    if (!walk.reachedEnd) {
        ending = walk.hitNodeBound ? ", stopped at node bound, end node not reached"
                                   : ", stopped at null link, end node not reached";
    }
    log(std::string(kLogPrefix) + " collection " + name + ": " + std::to_string(written) +
        " widgets with " + with + "; nodes walked " + std::to_string(walk.nodes) + ", tree size " +
        std::to_string(walk.treeSize) + ending);
}

} // namespace

// From what the probe measured in the editor host and from a capture of the editor
// window (docs/ui-geometry.md). Cells from the top-left corner of the oscillator
// section, whose rectangle is (0, 4.5, 3, 2.5).
const OscToggleLayout kOscToggleLayout{
    {1.2, 1.5, 1.8}, // centerX: three centres 0.3 apart, between MODULATOR, whose
                     // text ends at x 1.025, and CARRIER, whose text starts at x 2.08
    1.97,            // labelY: the caption's bounds centre. As drawn, the caption's
                     // ascenders start at about 1.964, below the bracket line at
                     // 1.931, and its body ends at about 2.046, above the square
    2.105,           // toggleY: the click rectangle's centre. The square is drawn from
                     // 2.105 to 2.205: below the caption and above the text of the
                     // title, which starts at 2.294
    0.1,             // toggleSize: the side of the square, about the height of the
                     // capitals, 0.0815. A stock square of 0.125 would leave 0.046
                     // between itself and the caption's body and 0.077 to the title's
                     // text; this one leaves 0.059 and 0.089
    0.29,
    0.28, // clickW, clickH: the rectangle spans y 1.965 to 2.245, below
          // the bracket line and below the bounds of the flanking dials,
          // which end at 1.962; it leaves 0.01 between neighbours 0.3 apart
};

SectionRect readSectionRect(const void* rect)
{
    return {
        floatAt(rect, b203::kRectXOffset), floatAt(rect, b203::kRectYOffset),
        floatAt(rect, b203::kRectWOffset), floatAt(rect, b203::kRectHOffset)
    };
}

const ml::Value* widgetProperty(const ml::Api& api, const void* widget, const char* name)
{
    if (widget == nullptr || api.treeValueAt == nullptr) {
        return nullptr;
    }
    const auto* tree = static_cast<const unsigned char*>(widget) + b203::kWidgetPropertyTreeOffset;
    return api.treeValueAt(tree, ml::makePath(name));
}

bool widgetFloats(
    const ml::Api& api, const void* widget, const char* name, float* out, size_t count
)
{
    const ml::Value* value = widgetProperty(api, widget, name);
    if (value == nullptr || value->dataPtr == nullptr ||
        (value->type != ml::kFloat && value->type != ml::kFloatArray) ||
        value->sizeInBytes != count * sizeof(float)) {
        return false;
    }
    std::memcpy(out, value->dataPtr, count * sizeof(float));
    return true;
}

bool widgetText(const ml::Api& api, const void* widget, const char* name, std::string* text)
{
    const ml::Value* value = widgetProperty(api, widget, name);
    if (value == nullptr || value->dataPtr == nullptr || value->type != ml::kText ||
        value->sizeInBytes == 0) {
        return false;
    }
    // The byte count is the text's length in bytes, without a terminator: the plugin and
    // the fake table store strlen bytes. The copy ends at a terminator when one lies
    // within the count, and never goes past what the count names.
    const auto* bytes = static_cast<const char*>(value->dataPtr);
    size_t length = 0;
    while (length < value->sizeInBytes && bytes[length] != '\0') {
        ++length;
    }
    text->assign(bytes, length);
    return true;
}

std::string describeTextWidget(const ml::Api& api, const void* widget)
{
    std::string text;
    if (!widgetText(api, widget, "text", &text)) {
        return {};
    }
    float bounds[4] = {};
    const bool hasBounds = widgetFloats(api, widget, "bounds", bounds, 4);
    float textSize = 0.f;
    const bool hasSize = widgetFloats(api, widget, "text_size", &textSize, 1);
    return "text=" + quoted(text) + " bounds=" + boundsText(bounds, hasBounds) +
           " text_size=" + (hasSize ? show(textSize) : "?");
}

std::string describeParamWidget(const ml::Api& api, const void* widget)
{
    std::string param;
    if (!widgetText(api, widget, "param", &param)) {
        return {};
    }
    float bounds[4] = {};
    const bool hasBounds = widgetFloats(api, widget, "bounds", bounds, 4);
    float size = 0.f;
    const bool hasSize = widgetFloats(api, widget, "size", &size, 1);
    return "param=" + quoted(param) + " bounds=" + boundsText(bounds, hasBounds) +
           " size=" + (hasSize ? show(size) : "?");
}

void readUiProbeFlag()
{
    const char* value = std::getenv("AALTO2MOD_UI_PROBE");
    g_uiProbe = value != nullptr && value[0] != '\0';
}

bool uiProbeEnabled()
{
    return g_uiProbe;
}

void logOscPanelGeometry(const ml::Api& api, const void* view, const void* rect, const LogSink& log)
{
    const SectionRect section = readSectionRect(rect);
    log(std::string(kLogPrefix) + " section: x=" + show(section.x) + " y=" + show(section.y) +
        " w=" + show(section.w) + " h=" + show(section.h) + " cells");

    log(std::string(kLogPrefix) +
        " view: toggleBoundsW=" + show(floatAt(view, b203::kViewToggleBoundsW)) +
        " toggleBoundsH=" + show(floatAt(view, b203::kViewToggleBoundsH)) +
        " toggleSize=" + show(floatAt(view, b203::kViewToggleSize)) +
        " labelW=" + show(floatAt(view, b203::kViewLabelSize)) +
        " labelH=" + show(floatAt(view, b203::kViewLabelSize + sizeof(float))) +
        " labelOffsetX=" + show(floatAt(view, b203::kViewLabelOffset)) +
        " labelOffsetY=" + show(floatAt(view, b203::kViewLabelOffset + sizeof(float))));

    if (!uiProbeEnabled()) {
        return;
    }
    const void* owner = pointerAt(view, b203::kCollectionViewOffset);
    if (owner == nullptr) {
        log(std::string(kLogPrefix) + ": the view holds no widget collections");
        return;
    }
    dumpCollection(api, owner, b203::kLabelCollectionOffset, "a text", describeTextWidget, log);
    dumpCollection(api, owner, b203::kCollectionOffset, "a param", describeParamWidget, log);
}

void makeToggleValues(
    const ml::Api& api, std::array<ml::NamedValue, kToggleValueCount>& values, const Rect& bounds,
    float size, const char* color, const char* indicator, const char* param
)
{
    // Zeroed first: an empty Path and an undefined Value under every entry. Each Value
    // is then constructed where it stays, so its dataPtr points at itself.
    values.fill(ml::NamedValue{});
    values[0].name = api.runtimePath("bounds"); // the click rectangle, in cells
    api.valueFromFloats(&values[0].value, {bounds.x, bounds.y, bounds.w, bounds.h});
    values[1].name = api.runtimePath("size"); // the side of the square drawn inside it
    api.valueFromFloat(&values[1].value, size);
    values[2].name = api.runtimePath("color");
    api.valueFromCString(&values[2].value, color);
    values[3].name = api.runtimePath("indicator");
    api.valueFromCString(&values[3].value, indicator);
    values[4].name = api.runtimePath("param"); // the parameter the toggle is bound to
    api.valueFromCString(&values[4].value, param);
}

namespace {

// One toggle: the name of its widget, the text of the caption above it and the
// parameter it is bound to. A stock toggle is named by one segment naming the control,
// as "input-unison" is (makeInputWidgets, 0x5be5c); these follow that.
struct OscToggleSpec {
    const char* widgetName;
    const char* labelText;
    const char* paramName;
};

// The three toggles from left to right, at kOscToggleLayout.centerX. The parameters
// are the three the params hook appends to the plugin's descriptions.
constexpr OscToggleSpec kOscToggles[kOscToggleCount]{
    {"osc-am", "am", "osc/am"},
    {"osc-timbre-mod", "timbre", "osc/timbre_mod"},
    {"osc-fm", "fm", "osc/fm"},
};

// A toggle's `color` and `indicator`. They are the oscillator section's own two
// colours, which makeOscWidgets builds as texts for its dials (0x68a2c, 0x68a40); the
// stock toggles carry their section's the same way. The plugin resolves a colour by
// its name when it draws a toggle (ToggleButton::draw, 0xf1a0c).
constexpr const char* kToggleColor = "osc_carrier_color";
constexpr const char* kToggleIndicator = "osc_carrier_indicator_color";

} // namespace

void addOscToggles(const ml::Api& api, void* view, const void* lev, const LogSink& log)
{
    void* const owner = pointerAt(view, b203::kCollectionViewOffset);
    if (owner == nullptr) {
        log("toggle: the view holds no widget collections");
        return;
    }
    // The collection every control with a parameter goes to, the stock toggles included
    // (makeInputWidgets, 0x5bfd0).
    void* const collection = static_cast<unsigned char*>(owner) + b203::kCollectionOffset;
    const SectionRect section = readSectionRect(lev);

    for (size_t i = 0; i < kOscToggleCount; ++i) {
        const OscToggleSpec& spec = kOscToggles[i];
        // The plugin's bounds are in the grid's cells: the section's origin goes in front
        // of what the layout counts from its corner.
        const Rect bounds = toggleRect(kOscToggleLayout, static_cast<int>(i), section.x, section.y);

        // The properties live here until the plugin has copied them. The initializer_list
        // hands over bitwise copies, which are raw bytes as far as this code is concerned:
        // nothing here destroys them, and the plugin only reads them. The originals are
        // destroyed through the object that holds them.
        std::array<ml::NamedValue, kToggleValueCount> values{};
        makeToggleValues(
            api, values, bounds, cellValue(kOscToggleLayout.toggleSize), kToggleColor,
            kToggleIndicator, spec.paramName
        );
        const ml::Path name = ml::makePath(spec.widgetName);
        api.addUniqueToggle(
            collection, name, {values[0], values[1], values[2], values[3], values[4]}
        );
        // Last to first, as the stock call site does (0x5bfe8–0x5c00c).
        for (size_t k = kToggleValueCount; k-- > 0;) {
            api.valueDtor(&values[k].value);
        }

        // The centre of the caption's bounds belongs at (centerX, labelY). The point handed
        // over is 0.06 above it: that is what addControlLabel adds back before it centres
        // a label (0x59564, 0x59578). The float between the text and the point is the size
        // the ABI still takes, though this build's addControlLabel ignores it: a label's
        // text size comes from the view (0x595a0), and both stock labels measure 0.125.
        // 0.125f is passed as a fixed requested value; it is no field of the layout.
        const ml::Vec2 labelPoint(
            cellValue(section.x + kOscToggleLayout.centerX[i]),
            cellValue(section.y + kOscToggleLayout.labelY - kControlLabelOffsetY)
        );
        api.addControlLabel(view, spec.labelText, 0.125f, labelPoint, nullptr);

        log(std::string("toggle ") + spec.widgetName + " bounds=" + rectText(bounds) +
            " param=" + spec.paramName);
    }
}

void logOscPanelAndAddToggles(const ml::Api& api, void* view, const void* lev, const LogSink& log)
{
    try {
        logOscPanelGeometry(api, view, lev, log);
    }
    catch (...) {
        log("onOscWidgets: failed to read the oscillator panel's geometry");
    }
    try {
        addOscToggles(api, view, lev, log);
    }
    catch (...) {
        log("onOscWidgets: failed to add the FM, AM and timbre toggles");
    }
}

} // namespace aalto2mod

// The two steps guard themselves. This guards what is around them, so that no
// exception ever leaves the hook for the plugin's code to find.
extern "C" void onOscWidgets(void* view, const void* lev)
{
    try {
        const auto log = [](const std::string& line) { aalto2mod::logLine(line); };
        aalto2mod::logOscPanelAndAddToggles(aalto2mod::ml::pluginApi(), view, lev, log);
    }
    catch (...) {
        aalto2mod::logLine("onOscWidgets: failed outside its two steps");
    }
}
