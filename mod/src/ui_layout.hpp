#pragma once

// Where the FM, AM and timbre toggles go in the oscillator panel. The numbers come
// from the probe of docs/ui-geometry.md, which read the panel in the editor host.

namespace aalto2mod {

// Every value is in grid cells: the unit of the section rectangle, of every widget's
// bounds and of a toggle's size. The plugin scales cells by the cell's pixel size when
// it draws, so the layout holds at every window size.
//
// - rowCenterY: the vertical centre of the MODULATOR label's bounds.
// - centerX: three points that cut the strip between the right edge of MODULATOR and
//   the left edge of CARRIER into four equal parts.
// - toggleSize: the side of a toggle's square. 0.1 is a placeholder: it is only what
//   ToggleButton::draw falls back to for a toggle without a size. The stock squares
//   carry 0.125, 10 px where a cell is 80 px against 8 px for 0.1.
// - labelTextSize: the text size of the two labels.
struct OscToggleLayout {
  float rowCenterY;
  float centerX[3];
  float toggleSize;
  float labelTextSize;
};

extern const OscToggleLayout kOscToggleLayout;

}  // namespace aalto2mod
