#pragma once

// Where the AM, timbre and FM toggles go in the oscillator panel: the layout table, the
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

// How many toggles there are: AM, timbre and FM, from left to right.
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

// One caption above one square for each of the three toggles, the stock order: under
// the panel's bracket line and above the text of its title. Additions only: no stock
// widget moves.
//
// The order is the stock one because the room says so. Below the bracket line, at
// y 1.931, the panel is empty only down to the text of the title, at 2.294: 0.363
// cells, too little for a square in the row of the MODULATOR and CARRIER capitals with
// a caption below it. So the caption goes first, under the line, and the square under
// the caption.
//
// - centerX: the x of a toggle's square and of its caption, from left to right.
// - labelY: the y of the centre of the caption's bounds.
// - toggleY: the y of the centre of the click rectangle. The square is drawn inside it.
// - toggleSize: the side of the square, the toggle's `size` property. 0.10, about the
//   height of the capitals, where the stock squares are 0.125: between the caption's
//   body and the text of the title a stock square would leave 0.046 above it and 0.077
//   below, this one 0.059 and 0.089.
// - labelTextSize: the text size the caption is asked for, 0.125, the text size of
//   `MODULATOR` and `CARRIER`. It has no effect in this build: addControlLabel never
//   reads the `size` it is handed and takes a label's text size from the view instead
//   (0x595bc). The field stays because the layout was accepted with it, and its value
//   is passed on.
// - clickW, clickH: the size of the click rectangle, the toggle's `bounds`, centred on
//   (centerX, toggleY). It covers the caption and the square.
//
// The table is chosen for what the capture of the editor showed: a square about 0.05
// cells below the centre of its click rectangle, and the body of a caption about 0.045
// below the centre of its bounds, its ascenders about 0.02 above the body. Whether the
// plugin draws these things below what it is given, or the corner of the capture was
// 3 to 4 px too high, was not settled (docs/ui-geometry.md, "Two readings of two
// offsets"); the distances between the caption, the square, the bracket line and the
// title's text are the same under both.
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
inline float cellValue(double value)
{
    return static_cast<float>(value);
}

// The click rectangle of toggle i. Without an origin it is counted from the section's
// top-left corner; given the section's x and y it is what the plugin is handed, in the
// grid's cells.
//
// The rectangle is of the table's size and centred on (centerX[i], toggleY). With
// kOscToggleLayout it runs from y 1.965 to 2.245 and covers the caption and the square
// as they are drawn: the caption's body from 1.98375 to 2.04625, the square from 2.105
// to 2.205.
inline Rect
toggleRect(const OscToggleLayout& layout, int i, double originX = 0., double originY = 0.)
{
    return {
        cellValue(originX + layout.centerX[i] - layout.clickW / 2.),
        cellValue(originY + layout.toggleY - layout.clickH / 2.), cellValue(layout.clickW),
        cellValue(layout.clickH)
    };
}

} // namespace aalto2mod
