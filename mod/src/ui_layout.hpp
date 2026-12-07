#pragma once

// Where the FM, AM and timbre toggles go in the oscillator panel: the layout table, the
// click rectangle it gives each toggle, and the one offset of the plugin's own label
// function the table is written against.
//
// Every value is in grid cells, counted from the top-left corner of the oscillator
// section: the unit of the section rectangle, of every widget's bounds and of a
// toggle's size. The plugin scales cells by the cell's pixel size when it draws, so the
// layout holds at every window size. addOscToggles adds the section's origin before
// anything is handed to the plugin.
//
// The table is in double, so that a value is the decimal it is written as. A rectangle
// is computed from it in double and rounded to the float the plugin takes once, at the
// end (toggleRect).

#include <cstddef>

namespace aalto2mod {

// How many toggles there are: FM, AM and timbre, from left to right.
constexpr size_t kOscToggleCount = 3;

// A rectangle in grid cells: its top-left corner, then its width and height. The
// `bounds` of a widget as the plugin keeps them. The plugin's own ml::Rect is
// polymorphic and is never handed over by value.
struct Rect {
  float x, y, w, h;
};

// What AaltoSynthView::addControlLabel adds to the point it is handed before it centres
// a label on it: the y of the two floats at view + 0xeb0 (0x59564), which measures 0.06
// (docs/ui-geometry.md). A label whose text centre belongs at y is asked for at
// y - kControlLabelOffsetY.
constexpr double kControlLabelOffsetY = 0.06;

// One label above one square for each of the three toggles, under the mod index dial
// and between the MODULATOR and CARRIER labels. Additions only: no stock widget moves.
//
// - centerX: the x of a toggle's label and of its square, from left to right.
// - labelY: the y of the centre of the label's text.
// - toggleY: the y of the centre of the square.
// - toggleSize: the side of the square, the toggle's `size` property.
// - labelTextSize: the text size of the label, which is also the height of its bounds.
// - clickW, clickH: the size of the toggle's `bounds`, its click rectangle, which holds
//   the label and the square.
struct OscToggleLayout {
  double centerX[kOscToggleCount];
  double labelY;
  double toggleY;
  double toggleSize;
  double labelTextSize;
  double clickW;
  double clickH;
};

extern const OscToggleLayout kOscToggleLayout;

// A cell value rounded to the float the plugin takes, once, at the end of its
// computation: 1.20 - 0.145 then comes out as 1.055 and not as the float just above it.
inline float cellValue(double value) {
  return static_cast<float>(value);
}

// The click rectangle of toggle i. Without an origin it is counted from the section's
// top-left corner; given the section's x and y it is what the plugin is handed, in the
// grid's cells.
//
// The rectangle is of the table's size, centred on centerX[i] and on the stretch from
// the top of the label to the bottom of the square. With kOscToggleLayout that stretch
// is y 1.8575 to 2.1625, so the rectangle runs from toggleY - 0.25 to toggleY + 0.07.
inline Rect toggleRect(const OscToggleLayout& layout, int i, double originX = 0.,
                       double originY = 0.) {
  const double textTop = layout.labelY - layout.labelTextSize / 2.;
  const double squareBottom = layout.toggleY + layout.toggleSize / 2.;
  return {cellValue(originX + layout.centerX[i] - layout.clickW / 2.),
          cellValue(originY + (textTop + squareBottom) / 2. - layout.clickH / 2.),
          cellValue(layout.clickW), cellValue(layout.clickH)};
}

}  // namespace aalto2mod
