#include "ui.hpp"

#include "aalto_build.hpp"
#include "log.hpp"
#include "ui_layout.hpp"

#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

// The probe of the oscillator panel: what onOscWidgets logs. It only reads. A walk
// through the plugin's widget tree has no place in a normal session, so that part runs
// only when AALTO2MOD_UI_PROBE is set; the section rectangle and the view's floats are
// always written. What it all measures is in docs/ui-geometry.md.

namespace aalto2mod {
namespace {

// Every line of the probe starts with this, so that all of them can be told from the
// other lines in the log.
constexpr const char* kLogPrefix = "osc-ui";

// Set once by readUiProbeFlag, on the loading thread, and only read afterwards.
bool g_uiProbe = false;

// A float in its shortest spelling that reads back as the same float.
std::string show(float value) {
  char text[64];
  const std::to_chars_result result = std::to_chars(text, text + sizeof text, value);
  return std::string(text, result.ptr);
}

// The pointer at `offset` of `base`.
const void* pointerAt(const void* base, uint32_t offset) {
  const void* pointer;
  std::memcpy(&pointer, static_cast<const unsigned char*>(base) + offset, sizeof pointer);
  return pointer;
}

float floatAt(const void* base, uint32_t offset) {
  float value;
  std::memcpy(&value, static_cast<const unsigned char*>(base) + offset, sizeof value);
  return value;
}

// A text for the log: printable ASCII as it is, every other byte escaped, so that a
// widget's text cannot break the log's one line per entry.
std::string quoted(const std::string& text) {
  std::string out = "\"";
  for (const char byte : text) {
    const unsigned char c = static_cast<unsigned char>(byte);
    switch (byte) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20 || c > 0x7e) {
          char escaped[5];
          std::snprintf(escaped, sizeof escaped, "\\x%02x", unsigned{c});
          out += escaped;
        } else {
          out += byte;
        }
    }
  }
  return out + '"';
}

// [x y w h], or ? when the bounds could not be read.
std::string boundsText(const float (&bounds)[4], bool read) {
  if (!read) {
    return "?";
  }
  return "[" + show(bounds[0]) + " " + show(bounds[1]) + " " + show(bounds[2]) + " " +
         show(bounds[3]) + "]";
}

// Walks the collection at `offset` from `owner` and writes one line per widget that
// `describe` has something to say about, then the count line. The offset is how the
// plugin's own code tells the two collections apart, so it names them in the log too.
template <class Describe>
void dumpCollection(const ml::Api& api, const void* owner, uint32_t offset,
                    const char* with, Describe describe, const LogSink& log) {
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
  log(std::string(kLogPrefix) + " collection " + name + ": " + std::to_string(written) +
      " widgets with " + with + "; nodes walked " + std::to_string(walk.nodes) +
      ", tree size " + std::to_string(walk.treeSize));
}

}  // namespace

// From what the probe measured in the editor host (docs/ui-geometry.md). The bounds of
// MODULATOR run from x 0.4375 to 0.9375 and from y 6.4975 to 6.6225 cells, those of
// CARRIER begin at x 2.0625, and both labels are set in 0.125.
const OscToggleLayout kOscToggleLayout{
    6.56f,                       // rowCenterY: 6.4975 + 0.125 / 2
    {1.21875f, 1.5f, 1.78125f},  // centerX: 0.9375 + 1.125 * { 1, 2, 3 } / 4
    0.1f,                        // toggleSize: a placeholder, see ui_layout.hpp
    0.125f,                      // labelTextSize
};

SectionRect readSectionRect(const void* rect) {
  return {floatAt(rect, b203::kRectXOffset), floatAt(rect, b203::kRectYOffset),
          floatAt(rect, b203::kRectWOffset), floatAt(rect, b203::kRectHOffset)};
}

const ml::Value* widgetProperty(const ml::Api& api, const void* widget, const char* name) {
  if (widget == nullptr || api.treeValueAt == nullptr) {
    return nullptr;
  }
  const auto* tree =
      static_cast<const unsigned char*>(widget) + b203::kWidgetPropertyTreeOffset;
  return api.treeValueAt(tree, ml::makePath(name));
}

bool widgetFloats(const ml::Api& api, const void* widget, const char* name, float* out,
                  size_t count) {
  const ml::Value* value = widgetProperty(api, widget, name);
  if (value == nullptr || value->dataPtr == nullptr ||
      (value->type != ml::kFloat && value->type != ml::kFloatArray) ||
      value->sizeInBytes != count * sizeof(float)) {
    return false;
  }
  std::memcpy(out, value->dataPtr, count * sizeof(float));
  return true;
}

bool widgetText(const ml::Api& api, const void* widget, const char* name, std::string* text) {
  const ml::Value* value = widgetProperty(api, widget, name);
  if (value == nullptr || value->dataPtr == nullptr || value->type != ml::kText ||
      value->sizeInBytes == 0) {
    return false;
  }
  // The byte count includes the terminator. The text ends at a terminator, and never
  // past what the count names.
  const auto* bytes = static_cast<const char*>(value->dataPtr);
  size_t length = 0;
  while (length < value->sizeInBytes && bytes[length] != '\0') {
    ++length;
  }
  text->assign(bytes, length);
  return true;
}

std::string describeTextWidget(const ml::Api& api, const void* widget) {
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

std::string describeParamWidget(const ml::Api& api, const void* widget) {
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

void readUiProbeFlag() {
  const char* value = std::getenv("AALTO2MOD_UI_PROBE");
  g_uiProbe = value != nullptr && value[0] != '\0';
}

bool uiProbeEnabled() {
  return g_uiProbe;
}

void logOscPanelGeometry(const ml::Api& api, const void* view, const void* rect,
                         const LogSink& log) {
  const SectionRect section = readSectionRect(rect);
  log(std::string(kLogPrefix) + " section: x=" + show(section.x) + " y=" + show(section.y) +
      " w=" + show(section.w) + " h=" + show(section.h) + " cells");

  log(std::string(kLogPrefix) + " view: toggleBoundsW=" +
      show(floatAt(view, b203::kViewToggleBoundsW)) + " toggleBoundsH=" +
      show(floatAt(view, b203::kViewToggleBoundsH)) +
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

}  // namespace aalto2mod

extern "C" void onOscWidgets(void* view, const void* lev) {
  try {
    aalto2mod::logOscPanelGeometry(
        aalto2mod::ml::pluginApi(), view, lev,
        [](const std::string& line) { aalto2mod::logLine(line); });
  } catch (...) {
    aalto2mod::logLine("onOscWidgets: failed to read the oscillator panel's geometry");
  }
}
