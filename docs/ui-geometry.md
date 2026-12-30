# Oscillator panel geometry

What the osc-ui probe measured in the editor host, what a capture of the editor window
measured on top of it, and the layout of the FM, AM and timbre toggles placed by it. The
probe and the placement run at the end of
`AaltoSynthView::makeOscWidgets`, once per plugin instance, after every stock widget of
the panel exists: the probe reads the panel, then `addOscToggles` adds the three
toggles.

To read it again, on build 2.0.3 arm64 with the modded bundle:

```sh
python3 tools/bundles.py
AALTO2MOD_UI_PROBE=1 arch -arm64 build/bin/Release/editorhost.app/Contents/MacOS/editorhost \
    "$PWD/build/modded/Aalto 2 Modded.vst3"   # stays in the foreground: stop it when done
grep -E '^(osc-ui|toggle)' /tmp/aalto2mod.log
```

## The probe's lines

Verbatim from `/tmp/aalto2mod.log`, with `AALTO2MOD_UI_PROBE=1`:

```
installed osc-ui
osc-ui section: x=0 y=4.5 w=3 h=2.5 cells
osc-ui view: toggleBoundsW=0.46 toggleBoundsH=0.424 toggleSize=0.125 labelW=0.5 labelH=0.125 labelOffsetX=0 labelOffsetY=0.06
osc-ui collection 0x218 widget 8: text="CARRIER" bounds=[2.0625 6.4975 0.5 0.125] text_size=0.125
osc-ui collection 0x218 widget 9: text="MODULATOR" bounds=[0.4375 6.4975 0.5 0.125] text_size=0.125
osc-ui collection 0x218: 71 widgets with a text; nodes walked 111, tree size 111, end node reached
osc-ui collection 0x210: 86 widgets with a param; nodes walked 112, tree size 112, end node reached
```

The whole dump is 162 `osc-ui` lines: 71 widgets with a text in the collection at
`*(view + 8) + 0x218` and 86 with a param in the one at `+ 0x210`. Both walks reached the
end node after exactly as many nodes as the tree claims, which the last words of each
count line say: `, end node reached`. A walk stopped before the end node says which stop
it was: `, stopped at node bound, end node not reached` when the tree's node count is the
bound, or `, stopped at null link, end node not reached` when a null link ends it in a
malformed tree. Either can walk as many nodes as the tree claims and still not have
reached the end node when the claimed count is too small. The walk covers the top level
of each tree only: a node whose name has more than one segment holds no widget of its own
and is stepped over. All seven stock toggles are on that top level, one for each of the
seven `add_unique<ToggleButton, …>` call sites in the binary. Without the variable the
hook writes the `section` and `view` lines only.

The dump is written before the three toggles are added, so it lists the stock widgets
only. What the toggles were given is in the `toggle` lines (below).

## Units

- **Every length is in grid cells**: the section rectangle, the `bounds` of every widget,
  the `size` of a toggle, the `text_size` of a label. The plugin multiplies them by the
  cell's pixel size when it draws: `ToggleButton::draw` scales the bounds by the float at
  `DrawContext + 0x18` (0xf161c).
- **The probe cannot see the pixel size of a cell.** It exists only in the
  `DrawContext` at draw time. The pixels below assume 80 px per cell, the default editor
  of 800 × 592 logical px over a grid of 10 × 7 cells.
- **The floats at `view + 0x1020` and `+ 0x1024` are not the cell's pixel size.** They
  measure 0.46 and 0.424: the width and the height, in cells, of the bounds rectangle
  every stock toggle is given. `makeInputWidgets` stores them as the bounds' width and
  height unchanged (0x5bf0c, 0x5bf10). The float at `+ 0x1028` is the `size` those
  toggles are given.

## What the probe measured

The oscillator section is `Rect(0, 4.5, 3, 2.5)` cells. The two labels, in the
collection at `+ 0x218`:

| Label | `bounds` in cells | In pixels at 80 px | Centre |
|---|---|---|---|
| `MODULATOR` | x 0.4375 … 0.9375, y 6.4975 … 6.6225 | 35 … 75, 519.8 … 529.8 | (0.6875, 6.56) |
| `CARRIER` | x 2.0625 … 2.5625, y 6.4975 … 6.6225 | 165 … 205, 519.8 … 529.8 | (2.3125, 6.56) |

Both are set in `text_size` 0.125 cells, 10 px. Their bounds agree with what
`addControlLabel` computes: `{pos + [view + 0xeb0] − ½ · [view + 0xe98], [view + 0xe98]}`
with the positions `lev.xy + (0.6875, 2.0)` and `lev.xy + (2.3125, 2.0)`, the size
(0.5, 0.125) and the offset (0, 0.06).

**The strip between the two labels** runs from x 0.9375 to 2.0625 cells: 1.125 cells
wide, 90 px at 80 px. It is not free over its whole height. Its neighbours, from the
same dump:

| Widget | `bounds` in cells | Where it ends |
|---|---|---|
| `osc/index`, the mod index dial | [1.1875 5.663 0.625 0.674] | y 6.337, between x 1.1875 and 1.8125 |
| `osc/ratio`, the ratio dial | [0.25 5.538 0.875 0.924] | x 1.125, y 6.462 |
| `osc/pitch`, the pitch dial | [1.875 5.538 0.875 0.924] | x 1.875, y 6.462 |
| `COMPLEX OSCILLATOR`, the title | [0 6.68 3 0.25] | y 6.68 |

- From y 6.337, where the mod index dial's bounds end, to the title's at 6.68 there are
  0.343 cells, 27.4 px. Over that whole height the strip is free only between x 1.125
  and 1.875, where neither the index dial nor a flanking dial reaches: 0.75 cells, 60 px.
- At the edges the two flanking dials reach further down than the index dial, to
  y 6.462: the ratio dial's bounds end at x 1.125 and the pitch dial's start at x 1.875.
  Down to there they take the strip's outer 0.1875 cells on each side.
- Below y 6.462 the whole width of the strip is free: 1.125 cells, 90 px, over 0.218
  cells, 17.4 px. The `MODULATOR` and `CARRIER` row lies in this band.

The probe lists only widgets with a text or a param. `makeOscWidgets` also puts things
with neither into the same collection as the labels — three SVG images and the lines
`addLineLight` adds — and none of them is in the dump.

## What a capture of the window measured

The probe cannot see what is drawn. These numbers come from a capture of the host
window at native resolution, read in cells of 80 px from the top-left corner of the
oscillator section. Each band was measured on its own, so that each holds one thing
only. The cells are rounded, most to a hundredth and some to a thousandth; a pixel is
0.0125 cells, so no cell here is good to more than a pixel, and the corner itself is
uncertain by a few pixels (see the two readings of the offsets below):

| What | Cells |
|---|---|
| The bracket line | y 1.931, one pixel thick, from x 0.6 to 2.6 |
| The capitals of `MODULATOR` and `CARRIER` | y 2.056 to 2.1375; `MODULATOR` ends at x 1.025 and `CARRIER` starts at x 2.08 |
| The text of the title, `COMPLEX OSCILLATOR` | from y 2.294; its bounds start at 2.18, the text sits low in them |
| The drawn bottom of the mod index dial | y 1.781; its bounds end at 1.837. An earlier reading gave 1.81 |

- What draws the bracket line was not read. The probe cannot list it, so it has neither
  a text nor a param: one of the three SVG images `makeOscWidgets` adds, or one of the
  lines `addLineLight` adds. The first layout put its captions right on it: they were
  drawn from 1.9375 to 2.0125.
- Below the line the panel is empty down to the text of the title: 0.363 cells, 29 px.
  An earlier reading put that text at 2.394 and the band at 0.463 cells; with it a
  caption was placed below the square and landed on the text. The band is too short for
  a square in the row of the capitals with a caption below it.

**Two readings of two offsets.** Two offsets show on the capture, and every vertical
number of the layout below is chosen with them. Each was measured as a range; the
layout takes one value from each:

- On the capture, the centre of a toggle's square lies 0.04 to 0.056 cells below the
  centre of its click rectangle; 0.05 is taken. The stock `seq/host` has the centre of
  its bounds at 1.25 and its square at 1.30.
- On the capture, the lower-case body of a caption lies 0.04 to 0.05 cells below the
  centre of the caption's bounds; 0.045 is taken. The body is about 0.0625 tall, and its
  ascenders (`f`, `t`, `b`) reach about 0.02 above it. The capitals of a label lie about
  0.04 below the centre of their bounds: the bounds of `MODULATOR` are centred at 2.06
  and its capitals run from 2.056 to 2.1375.

The capture allows two readings of them, and does not say which is right:

1. The plugin draws these things below what it is given. The layout was chosen with
   this reading.
2. The corner of the capture is 3 to 4 px too high. For it speaks that the shift is of
   one size, 0.036 to 0.056 cells, on things that have nothing to do with one another:
   the square of a stock toggle against the centre of its bounds, the body of a caption
   against the centre of its bounds, and the capitals of a label against theirs. And the
   host window is 592 px high: take off its title bar of 28 px and the grid's 7 × 80 px,
   and 4 px are left unaccounted.

Under the second reading everything drawn is 3 to 4 px higher than the cells above say,
measured against the bounds the probe reads. The distances between one drawn thing and
another do not change under it, and neither does the layout: it was checked on the
distances between the caption, the square, the bracket line and the text of the title.
`ToggleButton::draw` computes the square's corner as the centre of the bounds less half
the side (0xf1c50–0xf1c68). Where an offset could come from in the plugin was not read.

## The layout of the three toggles

`addOscToggles` adds the three toggles after the probe has run, as additions only: no
stock widget is moved or changed. Each toggle is a `ToggleButton` with the five
properties of the stock ones, and its caption a `TextLabel` from the plugin's own
`addControlLabel`. `kOscToggleLayout` in `mod/src/ui_layout.hpp` holds every layout
number, in cells counted from the top-left corner of the oscillator section; the table is
in double and each edge is rounded to the plugin's float once. The caption's requested
text size is not in it: `addOscToggles` passes 0.125f, the stock labels' size, for the
float argument of `addControlLabel`, which this build ignores.

**The caption is above the square, the stock order, because the room says so.** Below
the bracket line at y 1.931 the panel is empty only down to the text of the title at
2.294: 0.363 cells, 29 px. That is too little for a square in the row of the
`MODULATOR` and `CARRIER` capitals, 2.056 to 2.1375, with a caption below it. So the
caption goes first, under the line, and the square under the caption.

**The square is 0.10 here, not the stock 0.125.** Between the caption's body and the
text of the title there is room for one square, and its centre is drawn 0.05 below the
centre of its rectangle. With the stock side of 0.125 the square would be drawn from
2.0925 to 2.2175: 0.046 under the caption's body and 0.077 above the title's text. The
capitals are 0.0815 tall; at 0.10 the square is drawn from 2.105 to 2.205 and has 0.059
and 0.089 to spare.

| Value | Cells | Pixels at 80 px | What it is, and where it lands as drawn |
|---|---|---|---|
| `centerX[0..2]` | 1.20, 1.50, 1.80 | 96, 120, 144 | The x of each square and caption, 0.3 apart. `MODULATOR` ends at x 1.025 and `CARRIER` starts at 2.08. A capture of the editor measured the captions 0.125 (`fm`), 0.14 (`am`) and 0.33 (`timbre`) wide; at these centres, left to right `am`, `timbre` and `fm`, that is x 1.13 … 1.27, 1.335 … 1.665 and 1.7375 … 1.8625: they touch neither one another nor the two capitals |
| `labelY` | 1.97 | 157.6 | The centre of the caption's bounds. As drawn, the caption's ascenders start at 1.96375, 2.6 px under the bracket line, and its body runs from y 1.98375 to 2.04625 |
| `toggleY` | 2.105 | 168.4 | The centre of the click rectangle. The square is drawn from y 2.105 to 2.205: 4.7 px under the caption's body and 7.1 px above the text of the title |
| `toggleSize` | 0.10 | 8 | The side of the square: about the height of the capitals, where the stock squares are 0.125 |
| caption text size argument | 0.125, fixed in `addOscToggles` | 10 | No field of `kOscToggleLayout`. `addControlLabel` takes a float in its ABI but never reads it in this build; a label's text size comes from `view + 0xea0` (0x595a0), where `MODULATOR` and `CARRIER` measure 0.125. `addOscToggles` passes that stock 0.125f as a fixed requested value |
| `clickW`, `clickH` | 0.29, 0.28 | 23.2, 22.4 | The click rectangle, y 1.965 to 2.245: below the bracket line and below the bounds of the flanking dials, which end at 1.962; it covers the caption's body and the square, and leaves 0.01 between neighbours |

The positions in the table are with the two offsets taken. Over the whole measured
range of both the order never changes: the ascenders start 2.2 to 3.0 px under the
bracket line, 3.5 to 5.6 px stay between the caption's body and the square, and 6.6 to
7.9 px between the square and the title's text. These are distances between drawn
things, so they hold under either reading of the offsets.

The click rectangle's top, 1.965, is level with the tips of the caption's ascenders as
the capture has them, which start at 1.96375 with the offset taken and at 1.95875 at
the near end of the range: within half a pixel either way. (Under the second reading of
the offsets the tips are 3 to 4 px above it.) Its bottom, 2.245, is 0.065 into the
bounds of the title, which are empty there — the title's text starts at 2.294. The
stock hit rectangle, 0.46 by 0.424, does not fit: three side by side are 1.38 cells
wide, more than the 1.125 between `MODULATOR` and `CARRIER`, and one alone is taller
than the 0.363 cells between the line and the title's text.

**What each toggle is given**, all in cells:

| Toggle | Widget name | Caption | Parameter | Click rectangle, its `bounds` | Square as drawn | Caption asked for at |
|---|---|---|---|---|---|---|
| AM | `osc-am` | `am` | `osc/am` | [1.055 1.965 0.29 0.28] | centre (1.20, 2.155), 0.10 | (1.20, 1.91) |
| Timbre | `osc-timbre-mod` | `timbre` | `osc/timbre_mod` | [1.355 1.965 0.29 0.28] | centre (1.50, 2.155), 0.10 | (1.50, 1.91) |
| FM | `osc-fm` | `fm` | `osc/fm` | [1.655 1.965 0.29 0.28] | centre (1.80, 2.155), 0.10 | (1.80, 1.91) |

- The square's centre is 0.05 below the centre of its rectangle, hence 2.155; with a
  side of 0.10 it is drawn from 2.105 to 2.205.
- The caption is asked for at y 1.91: `addControlLabel` adds 0.06 to the point it is
  given (the float at `view + 0xeb4`) before it centres a label's bounds there, so the
  centre of the bounds lands at 1.97. A label's bounds are 0.5 by 0.125 whatever its
  text, and its text size comes from the view, 0.125, not from the float the call passes.
- The toggle's `color` and `indicator` are the two colours of the carrier's dials,
  `osc_carrier_color` and `osc_carrier_indicator_color`.
- Everything is moved by the section's origin before it is handed to the plugin; the
  oscillator section is at (0, 4.5), so the first rectangle reaches the plugin as
  [1.055 6.465 0.29 0.28].

## The toggle lines in the log

One line per toggle, with the bounds it was given in the grid's cells and its
parameter:

```
toggle osc-am bounds=[1.055 6.465 0.29 0.28] param=osc/am
toggle osc-timbre-mod bounds=[1.355 6.465 0.29 0.28] param=osc/timbre_mod
toggle osc-fm bounds=[1.655 6.465 0.29 0.28] param=osc/fm
```

They are written without `AALTO2MOD_UI_PROBE`, like the `section` and `view` lines. A
step of the hook that throws is named by its own line, `onOscWidgets: failed to read
the oscillator panel's geometry` or `onOscWidgets: failed to add the FM, AM and timbre
toggles`; the other step still runs.

## The stock toggles

Seven stock toggles exist, none of them in the oscillator panel: one for each of the
seven `add_unique<ToggleButton, …>` call sites (0x5bfe4, 0x5e814, 0x5ea58, 0x5f344,
0x65c6c, 0x67c18, 0x67e3c). Each is made with the five properties `bounds`, `size`,
`color`, `indicator` and `param`. What they measure, in cells:

| `param` | `bounds` | Centre of the bounds | `size` | Square at 80 px | Label with the same centre x | Label centre |
|---|---|---|---|---|---|---|
| `seq/host` | [1.02 1.038 0.46 0.424] | (1.25, 1.25) | 0.125 | 10 px | `sync` | (1.25, 1.06) |
| `seq/loop` | [1.02 1.488 0.46 0.424] | (1.25, 1.7) | 0.125 | 10 px | `loop` | (1.25, 1.51) |
| `seq/quantize` | [3.52 1.488 0.46 0.424] | (3.75, 1.7) | 0.125 | 10 px | `quant` | (3.75, 1.51) |
| `input/unison` | [0.52 1.838 0.46 0.424] | (0.75, 2.05) | 0.125 | 10 px | `unison` | (0.75, 1.86) |
| `env1/xvel` | [7.02 2.453 0.46 0.424] | (7.25, 2.665) | 0.125 | 10 px | `x vel` | (7.25, 2.435) |
| `env2/xenv1` | [9.52 1.998 0.46 0.424] | (9.75, 2.21) | 0.125 | 10 px | `x env1` | (9.75, 1.98) |
| `env2/xvel` | [9.52 2.453 0.46 0.424] | (9.75, 2.665) | 0.125 | 10 px | `x vel` | (9.75, 2.435) |

`seq/range` shares the bounds dimensions, [3.52 1.038 0.46 0.424], but has `size` 0.15
and comes from none of the seven call sites: it is another kind of widget.

**`bounds` is the hit rectangle, `size` the square drawn inside it.**

- `ToggleButton::processGUIEvent` tests the event against the widget's `bounds`
  (`0xf0474`–`0xf04a0`), and `TextLabel::processGUIEvent` (`0xe92a4`) does nothing. The
  click rectangle of each of the three mod toggles covers its caption as well as its
  square, so clicking that caption toggles the parameter.
- `bounds` is 0.46 × 0.424 cells for every stock toggle, 36.8 × 33.92 px at 80 px: the
  two view floats above, centred on the toggle's position. `makeInputWidgets` builds it
  as `{pos − ½ · (0.46, 0.424), (0.46, 0.424)}` (0x5bef0–0x5bf10).
- `size` is the side of the square, in cells. `ToggleButton::draw` turns it into pixels
  with the cell's pixel size cut to a whole number: side = `size` × int(px per cell)
  (0xf1c34–0xf1c48). The stock 0.125 is 10 px.
- The square is centred in the bounds: its top-left corner is the bounds' centre less
  half the side (0xf1c50–0xf1c68, then `nvgRect` with width = height = side). A capture
  of the editor shows the drawn square about 0.05 cells below that centre ("What a
  capture of the window measured").
- A toggle without a `size` property draws with 0.1 (0xf189c). No stock toggle lacks
  one, so 0.1 is a fallback, not a stock value.
- `ToggleButton::draw` draws no text. The stock labels are separate `TextLabel`s, 0.5 ×
  0.125 cells, with the toggle's centre x and their centre 0.19 cells above the centre
  of the toggle's bounds (15.2 px) in the sequencer and the input section, 0.23 cells
  (18.4 px) in the envelopes.
