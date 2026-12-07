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
// a label's bounds on it: the y of the two floats at view + 0xeb0 (0x59564), which
// measures 0.06 (docs/ui-geometry.md). A label whose bounds centre belongs at y is
// asked for at y - kControlLabelOffsetY.
constexpr double kControlLabelOffsetY = 0.06;

// One square in the row of the MODULATOR and CARRIER capitals, with its caption below
// it, for each of the three toggles. Additions only: no stock widget moves.
//
// The caption is below the square, the other way round from the stock toggles, whose
// captions sit above theirs. The panel has a bracket line at y 1.931, a thin image one
// pixel thick from x 0.6 to 2.6, which leaves no room above the squares; and the panel
// prints the title of a section below its content, so a caption under a square goes
// with the panel.
//
// - centerX: the x of a toggle's square and of its caption, from left to right.
// - toggleY: the y of the centre of the click rectangle. The square is drawn inside it.
// - labelY: the y of the centre of the caption's bounds.
// - toggleSize: the side of the square, the toggle's `size` property.
// - labelTextSize: the text size of the caption, which is also the height of its bounds.
// - clickW, clickH: the size of the click rectangle, the toggle's `bounds`, centred on
//   (centerX, toggleY). It holds the square; the caption lies outside it, so a click on
//   the caption does nothing.
//
// What the plugin draws is a little below what it is given: a square about 0.05 cells
// below the centre of its click rectangle, and the body of a caption about 0.055 below
// the centre of its bounds (docs/ui-geometry.md). The table is chosen with that in
// mind.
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
// The rectangle is of the table's size and centred on (centerX[i], toggleY). With
// kOscToggleLayout it runs from y 1.965 to 2.195 and holds the square as it is drawn,
// from 2.0675 to 2.1925.
inline Rect toggleRect(const OscToggleLayout& layout, int i, double originX = 0.,
                       double originY = 0.) {
  return {cellValue(originX + layout.centerX[i] - layout.clickW / 2.),
          cellValue(originY + layout.toggleY - layout.clickH / 2.),
          cellValue(layout.clickW), cellValue(layout.clickH)};
}

}  // namespace aalto2mod
