# Oscillator panel geometry

What the osc-ui probe measured in the editor host, and the layout of the FM, AM and
timbre toggles that follows from it. The probe runs at the end of
`AaltoSynthView::makeOscWidgets`, once per plugin instance, after every stock widget of
the panel exists.

To read it again, on build 2.0.3 arm64 with the modded bundle:

```sh
python3 tools/bundles.py
AALTO2MOD_UI_PROBE=1 arch -arm64 build/bin/Release/editorhost.app/Contents/MacOS/editorhost \
    "$PWD/build/modded/Aalto 2.vst3"   # stays in the foreground: stop it when done
grep osc-ui /tmp/aalto2mod.log
```

## The probe's lines

Verbatim from `/tmp/aalto2mod.log`, with `AALTO2MOD_UI_PROBE=1`:

```
installed osc-ui
osc-ui section: x=0 y=4.5 w=3 h=2.5 cells
osc-ui view: toggleBoundsW=0.46 toggleBoundsH=0.424 toggleSize=0.125 labelW=0.5 labelH=0.125 labelOffsetX=0 labelOffsetY=0.06
osc-ui collection 0x218 widget 8: text="CARRIER" bounds=[2.0625 6.4975 0.5 0.125] text_size=0.125
osc-ui collection 0x218 widget 9: text="MODULATOR" bounds=[0.4375 6.4975 0.5 0.125] text_size=0.125
osc-ui collection 0x218: 71 widgets with a text; nodes walked 111, tree size 111
osc-ui collection 0x210: 86 widgets with a param; nodes walked 112, tree size 112
```

The whole dump is 162 `osc-ui` lines: 71 widgets with a text in the collection at
`*(view + 8) + 0x218` and 86 with a param in the one at `+ 0x210`. Both walks reached the
end node after exactly as many nodes as the tree claims. The walk covers the top level of
each tree only: a node whose name has more than one segment holds no widget of its own
and is stepped over. All seven stock toggles are on that top level, one for each of the
seven `add_unique<ToggleButton, …>` call sites in the binary. Without the variable the
hook writes the `section` and `view` lines only.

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

## What was measured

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
wide, 90 px at 80 px. Its neighbours, from the same dump:

| Widget | `bounds` in cells | Where it ends |
|---|---|---|
| `osc/index`, the mod index dial | [1.1875 5.663 0.625 0.674] | y 6.337 |
| `osc/ratio`, the ratio dial | [0.25 5.538 0.875 0.924] | x 1.125, y 6.462 |
| `osc/pitch`, the pitch dial | [1.875 5.538 0.875 0.924] | x 1.875, y 6.462 |
| `COMPLEX OSCILLATOR`, the title | [0 6.68 3 0.25] | y 6.68 |

Below the mod index dial and above the title, y 6.337 … 6.68 cells, the strip is free
over its whole height: 0.343 cells, 27.4 px.

- Down to y 6.462 the ratio and the pitch dial take its left and right edge, which
  leaves x 1.125 … 1.875: 0.75 cells, 60 px.
- Below y 6.462 the whole width of the strip is free: 1.125 cells, 90 px, over
  0.218 cells, 17.4 px. The `MODULATOR` and `CARRIER` row lies in this band.

The bracket above the labels is drawn by an SVG image, which has neither a text nor a
param, so the probe does not see it.

## The layout of the three toggles

`kOscToggleLayout` in `mod/src/ui_layout.hpp`, all in cells:

| Value | Cells | Pixels at 80 px | How it follows from the measurements |
|---|---|---|---|
| `rowCenterY` | 6.56 | 524.8 | The vertical centre of the `MODULATOR` bounds: 6.4975 + 0.125 / 2 |
| `centerX[0]` | 1.21875 | 97.5 | The strip 0.9375 … 2.0625 cut into four equal parts of 0.28125: 0.9375 + 1 · 0.28125 |
| `centerX[1]` | 1.5 | 120 | 0.9375 + 2 · 0.28125: straight under the mod index dial |
| `centerX[2]` | 1.78125 | 142.5 | 0.9375 + 3 · 0.28125 |
| `toggleSize` | 0.1 | 8 | A placeholder. It is what `ToggleButton::draw` falls back to for a toggle without a `size`; the stock squares carry 0.125 |
| `labelTextSize` | 0.125 | 10 | The `text_size` of both labels |

The centres are 0.28125 cells apart, 22.5 px at 80 px: 12.5 px between two 10 px squares,
and 22.5 px of room for a label under each. The layout is provisional until the toggles
are drawn and seen; this table is what it will be adjusted against.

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

- `bounds` is 0.46 × 0.424 cells for every stock toggle, 36.8 × 33.92 px at 80 px: the
  two view floats above, centred on the toggle's position. `makeInputWidgets` builds it
  as `{pos − ½ · (0.46, 0.424), (0.46, 0.424)}` (0x5bef0–0x5bf10).
- `size` is the side of the square, in cells. `ToggleButton::draw` turns it into pixels
  with the cell's pixel size cut to a whole number: side = `size` × int(px per cell)
  (0xf1c34–0xf1c48). The stock 0.125 is 10 px.
- The square is centred in the bounds: its top-left corner is the bounds' centre less
  half the side (0xf1c50–0xf1c68, then `nvgRect` with width = height = side).
- A toggle without a `size` property draws with 0.1 (0xf189c). No stock toggle lacks
  one, so 0.1 is a fallback, not a stock value.
- `ToggleButton::draw` draws no text. The stock labels are separate `TextLabel`s, 0.5 ×
  0.125 cells, with the toggle's centre x and their centre 0.19 cells above the square's
  (15.2 px) in the sequencer and the input section, 0.23 cells (18.4 px) in the
  envelopes.
