# Aalto 2 build 2.0.3: the arm64 slice

Reference for the build the mod targets: the address table the mod is built on, and the
corrections to `aalto2-mod-handoff.md` found since the handoff was written. The same values
are constants in `mod/src/aalto_build.hpp`, in `namespace aalto2mod::b203`.

**Everything here is per build.** A vendor update overwrites the plugin and moves every
address in this file.

## Build identity

| What | Value |
|---|---|
| `Aalto 2`, universal file | SHA-256 `058cf759642f0285856a04ee587612a746a96cfa796fd70ab3e8d92c022ff500`, 19,052,160 bytes |
| x86_64 slice | file offset `0x4000`, 10,093,744 bytes, SHA-256 `52f01fad90b775061de435e598631a567853f5426f4432f8cb2fc6e1f1236022` |
| arm64 slice | file offset `0x9a8000`, 8,926,848 bytes, SHA-256 `b8bfe203a2cc492b6bf79698cdcd203d688856b07dcd12179f804510314e9b04` |

Only the arm64 slice is analysed and patched. The x86_64 slice is left as it is.

## Binary facts

- The arm64 slice is a non-PIE `MH_BUNDLE` with `vmaddr 0`. Its Mach-O header flags are
  `0x818085`: `NOUNDEFS DYLDLINK TWOLEVEL WEAK_DEFINES BINDS_TO_WEAK MH_HAS_TLV_DESCRIPTORS`.
  The `MH_PIE` bit `0x200000` is clear. Every address in this file is therefore an unslid
  virtual address, and also an offset into the thin slice.
- `__TEXT` is `vmaddr 0`, `vmsize 0x458000`, `maxprot 5` and `initprot 5`: read and
  execute, never writable. Code can only be changed by making a page writable first.
- 32 load commands of 4,880 bytes (`0x1310`). They end at `0x1330`. The first section,
  `__text`, starts at `0x5f78`. The 19,528 bytes in between are zero: room for new load
  commands.
- Code cave: `0x457180` to `0x458000`, 3,712 zero bytes. It is the tail of `__TEXT`, right
  after `__eh_frame` (`0x457078`, 264 bytes), so it is executable.
- The binary is unstripped. `ml::Path` appears in the symbol table as
  `ml::GenericPath<ml::Symbol>`, for example `ml::runtimePath(char const*)` and
  `ml::ParameterStore::getRealFloatValueAtPath(ml::GenericPath<ml::Symbol>) const`.
- Some functions have two symbols at one address, the complete-object and base-object
  constructor (`C1`/`C2`) of the same class. That is a folded pair, not two functions.

## Hook sites

A hook replaces the word at the site with a branch to its stub. The stub executes the
displaced instruction, which is that same word, and continues at "Return to".

| Hook | Site | Original word | Displaced instruction | Return to | Function that holds the site |
|---|---|---|---|---|---|
| params | `0x8450` | `0xa94dd3f3` | `ldp x19, x20, [sp, #0xd8]` | `0x8454` | `AaltoSynth::AaltoSynth()` |
| voice | `0x27c14` | `0x91058260` | `add x0, x19, #0x160` | `0x27c20` | `AaltoSynth::processVoice(int, Voice const&, …)` |
| core-timbre | `0x17674c` | `0x290032ad` | `stp w13, w12, [x21]` | `0x176750` | `aalto::AaltoOscillator::processCore` |
| after-core | `0x17a66c` | `0x52800009` | `mov w9, #0` | `0x17a670` | `aalto::AaltoOscillator::operator()` |
| timbre-meter | `0x2866c` | `0x9132a108` | `add x8, x8, #0xca8` | `0x28670` | `AaltoSynth::processVoice(int, Voice const&, …)` |
| am-meter | `0x2017c` | `0x3947f268` | `ldrb w8, [x19, #0x1fc]` | `0x20180` | `AaltoSynth::processBlock(…)` |
| osc-ui | `0x6b7dc` | `0xf85583a8` | `ldur x8, [x29, #-0xa8]` | `0x6b7e0` | `AaltoSynthView::makeOscWidgets(ml::Rect)` |
| move-list | `0x73324` | `0x6db82beb` | `stp d11, d10, [sp, #-0x80]!` | `0x73328` | `AaltoSynthView::setupWidgets()` |

Every return point is four bytes past its site, but the voice hook's. The two stock
instructions after the voice site put the oscillator's input block into `x1`
(`0x27c18`, `0x27c1c`) and the call is `0x27c20`: the hook's C entry returns the block
the oscillator is to read, the stub moves it into `x1`, and the stub resumes at the call.
The osc-ui site is the stack-protector load at the single normal exit of
`makeOscWidgets`; see "The osc-ui site" below. The move-list site is the first
instruction of `setupWidgets`; see "The move-list site" below.

There are eight hook sites. The site `0x17665c` in `AaltoOscillator::processCore`, first
taken for the FM gate, is not one: the gate is the voice hook's work, which has the
oscillator called with a copy of its input block in which the index row is zero
(`gatedInput` in `mod/src/osc_state.cpp`). (Corrected on 2026-12-08: this table listed
that site as a sixth hook. The same day the gate stopped zeroing the index row in the
plugin's own block, which it had done until then: "The modulation meter" below says
why.) The voice hook also keeps the plugin's own index row in the oscillator's entry,
which the AM and timbre routes take their depth from: "The patcher" below. The
timbre-meter site was added the same day: it stands after the oscillator
stage of `processVoice`, and "The modulation display" below says what it is for. The
move-list site was added on 2026-12-10. The am-meter site was added on 2026-12-31: it
sits in the publisher of `processBlock`, before the editor check of a one-voice meter's
pair, and "The carrier-out meter hook" below says what it is for.

## Plugin functions called by absolute address

The mod never calls these directly. They are reached through one table of function
pointers, so that code built on them can be tested against a fake.

| Constant | Address | As the symbol table names it |
|---|---|---|
| `kFnRuntimePath` | `0x2778cc` | `ml::runtimePath(char const*)` |
| `kFnValueCtorCStr` | `0x28890c` | `ml::Value::Value(char const*)` |
| `kFnValueCtorFloat` | `0x288694` | `ml::Value::Value(float)` |
| `kFnValueCtorInt` | `0x2886c8` | `ml::Value::Value(int)` |
| `kFnValueCtorFloatList` | `0x2886e0` | `ml::Value::Value(std::initializer_list<float>)` |
| `kFnValueDtor` | `0x288658` | `ml::Value::~Value()` |
| `kFnValueEq` | `0x288bf4` | `ml::Value::operator==(ml::Value const&) const` |
| `kFnPropertyTreeCtor` | `0x1f365c` | `ml::PropertyTree::PropertyTree(std::initializer_list<ml::NamedValue> const&)` |
| `kFnTreeValueAt` | `0x1b4220` | `ml::Tree<ml::Value, ml::Symbol, std::__1::less<ml::Symbol>>::operator[](ml::GenericPath<ml::Symbol>) const` |
| `kFnRealFloatValueAtPath` | `0xc227c` | `ml::ParameterStore::getRealFloatValueAtPath(ml::GenericPath<ml::Symbol>) const` |
| `kFnAddUniqueToggle` | `0x5d57c` | `ml::Collection<ml::Widget>::add_unique<ToggleButton, std::initializer_list<ml::NamedValue>>(ml::GenericPath<ml::Symbol>, std::initializer_list<ml::NamedValue>)` |
| `kFnAddControlLabel` | `0x59418` | `AaltoSynthView::addControlLabel(char const*, float, ml::Vec2, char const*)` |
| `kFnOperatorNew` | `0x2cc194` | no function: entry 141 of `__stubs`, the lazy-binding stub for `__Znwm`, which is `operator new(unsigned long)` |
| `kFnVactrolCalcCoeffs` | `0x166d3c` | `ml::Vactrol::calcCoeffs()` |
| `kFnVactrolProcessBlock` | `0x166e80` | `ml::Vactrol::operator()(ml::SignalBlockArrayBase<float, -1> const&)` |

Arguments follow the Apple arm64 convention:

- `ml::Path ml::runtimePath(const char*)` returns its 128-byte result through the hidden
  pointer in `x8`.
- `ml::Value::Value(std::initializer_list<float>)` takes `x1` = data and `w2` = count.
- `add_unique<ToggleButton, …>` takes `x0` collection, `x1` `ml::Path*`, `x2` data and
  `w3` count.
- `AaltoSynthView::addControlLabel(const char* text, float size, ml::Vec2 pos,
  const char* color)` takes `x0` view, `x1` text, `s0` size, `x2` `Vec2*` and `x3` color.
- `ml::Vactrol::calcCoeffs()` takes `x0` = the object. Its block form,
  `ml::Vactrol::operator()(const ml::SignalBlockArrayBase<float>&)`, takes `x0` = the
  object and `x1` = the 64 input floats, and returns 64 floats, 256 bytes, through the
  hidden pointer in `x8`. It writes them with 16-byte stores, so that address has to be
  16 bytes aligned; the function-pointer type returns them by value as a struct of 64
  floats, which makes clang pass the address of a 16-aligned temporary in `x8`
  ("ml::Vactrol"). `ml::Vactrol::process(float)`, `x0` = the object and `s0` = the
  sample, is in the slice but is called from nowhere in it.

A stock use of `kFnOperatorNew` is at `0x6bdd8` in `add_unique<SVGImage, …>`:
`mov w0, #0x218` then `bl 0x2cc194`.

## Object layouts

The layouts come from the public madronalib headers. The plugin's own code shows the
same offsets: the `ml::Value` constructors and destructor, the `ml::PropertyTree`
constructor and `ml::runtimePath`.

- `ml::Value` is 64 bytes: `localData[48]`, `dataPtr` at 48, `type` at 56, `sizeInBytes` at
  60. `dataPtr` equals the object itself while the value is stored inline.
- `ml::Path` is 128 bytes: `elements[15]`, the 64-bit FNV-1a hash of each segment, then
  `size` at 120 and `copy` at 121.
- `ml::NamedValue` is 192 bytes: a `Path name`, then a `Value value`.
- `ml::PropertyTree` is 88 bytes, one `Tree<ml::Value>`. A `Tree` is its own root node: a
  `std::map` of 24 bytes, then the value.
- `ml::Vec2` is 24 bytes and polymorphic: a vptr at 0, then `x` at 8 and `y` at 12, then
  eight bytes `addControlLabel` does not read. The vptr is `__ZTVN2ml4Vec2E` (0x486e48)
  two header words in, 0x486e58.
- `ml::Vactrol` is 32 bytes, eight floats. The plugin's constructor, `calcCoeffs` and the
  step inlined in the block form show the offsets; see "ml::Vactrol".

Path segment hashes. `ml::Path` hashes every `/`-separated segment with 64-bit FNV-1a
(offset basis `0xcbf29ce484222325`, prime `0x100000001b3`, over the segment's bytes alone),
so the mod can build identical paths itself.

| Segment | Hash |
|---|---|
| `osc` | `0x19feb01921c2125c` |
| `fm` | `0x08985707b541cfdc` |
| `am` | `0x089c3707b5458253` |
| `timbre_mod` | `0x70f2598c2d72dd1f` |
| `index` | `0x83cf8e8f9081468b` |

Calling convention, as it matters for the mod:

- A `ml::Path` result or argument is 128 bytes, so declare it **by value** in
  function-pointer types. clang then uses the hidden result register `x8` and passes a
  reference, as the plugin does.
- `ml::Vec2` is passed by reference in `x2` at every stock call site, so declare a
  non-trivial copy constructor for it. `addControlLabel` loads only the pair at +8
  (0x59560). Its `float size` argument is dead in this build: the stock call sites do
  not set `s0`, and the label's `text_size` comes from `view + 0xea0` (0x595a0).
- `std::initializer_list` is two words, data and count. The `PropertyTree` constructor
  takes it by `const&`.
- The plugin links the system `libc++` (`std::__1`), the same as a dylib built here, so
  `std::initializer_list` and `operator new` interoperate.

## Structures

**`AaltoSynth`.**

- `AaltoSynth + 0x28` is the `ParameterStore`. The constructor passes `this + 0x28` to
  `setParameterInfo` and to `setDefaults`: the `add` that makes the argument is at
  `0x84c8` and at `0x84ec`, and the `bl` that calls is at `0x84d0` and at `0x84f0`.
- `AaltoSynth + 0xf8` is its real-value tree, the one `processVoice` reads: `processVoice`
  passes `x22 + 0xf8` as the first argument at eleven places, the first `0x22748`.
- `AaltoSynth + 0x27c28` holds the patcher's matrix, the 128 bytes `processBlock` copies
  there from the state's `patcher_matrix` ("The patcher").
- Voice k is at `synth + k × 0x4660` (`mov w9, #0x4660` at `0x22248`, `smaddl x20, w1, x9, x0`
  at `0x22250`). The oscillator is at `voice + 0x4b0`: `x19 = voice + 0x350` (`0x2227c`),
  then `x19 + 0x160` is the oscillator.

**`AaltoOscillator::processCore`** (`0x17652c`, 6,352 bytes).

- `x0` = `this`; `x1`…`x7` = `in1`…`in7`. `in8`, `in9` and `out` are on the stack at
  `fp + 0x10`, `fp + 0x18` and `fp + 0x20`, where `fp` is `sp` at entry minus `0x10`.
- `x8` on entry is the hidden result buffer that receives the carrier. `out` keeps the
  modulator and is not overwritten.
- `x21` holds `this` after the prologue, and `x19` holds the result buffer.
- The first loop, head at `0x176660`, reads `in6` first: the modulator pitch increment.
  Its only read of `in7` is at `0x1766dc`, and it never uses `x17`.

**`AaltoOscillator::operator()`** (`0x177dfc`, 11,152 bytes) calls `processCore` twice per
64-sample block.

- It reads the block it is called with only at the top of its call, from `0x177e58` to
  `0x17822c`: through `x1` and through `x21`, which the prologue sets to `x1` and
  reassigns at `0x178770`. Every read is 128 bits at a multiple of 16, all of the
  0x800 bytes are read, and nothing is stored through either register. So a block
  handed to it in place of the plugin's own has to be 16 bytes aligned, and it is only
  read before the first call to `processCore`.
- At the after-core hook, relative to `sp`:

| What | Offset |
|---|---|
| carrier, the buffer passed in `x8` | `0x1560` |
| `in1` … `in6` | `0x1460`, `0x1260`, `0x1160`, `0x1060`, `0xf60`, `0xd60` |
| `in7` | `0xb60` |
| `in8` | `0x960` |
| `in9` | `0x760` |
| pointer to the modulator buffer | stored at `[sp + 0x4d0]` |

Before the first call to `processCore` it runs the oscillator's two `ml::Vactrol`s, one
call each to `ml::Vactrol::operator()` at `0x166e80` ("ml::Vactrol"):

- The second, at `this + 0x100`, on a copy of bytes `0x400`…`0x4ff` of the block, its
  row 4: copied to `sp + 0x1e60` from `0x177f38` to `0x177f54`; `add x0, x0, #0x100` at
  `0x177f64`; the call at `0x177f70`; its result at `sp + 0x1b60`.
- The first, at `this + 0xe0`, on a copy of bytes `0x300`…`0x3ff` of the block, its
  row 3: copied to the same `sp + 0x1e60` from `0x1780e4` to `0x178140`; `add x0, x22,
  #0xe0` at `0x178154`; the call at `0x178160`; its result at `sp + 0x1960`.

**`AaltoSynth::processVoice`** (`0x221f0`, 42,472 bytes).

- `x22` is the `AaltoSynth*`.
- The 8-row oscillator input is at `sp + 0x1d40 + 0x100·k`.
- The oscillator is `x19 + 0x160`. The call is at `0x27c20`:

  | Address | Instruction |
  |---|---|
  | `0x27c0c`–`0x27c10` | `x8 = sp + 0x1040` |
  | `0x27c14` | `add x0, x19, #0x160` (the voice hook's site) |
  | `0x27c18`–`0x27c1c` | `x1 = sp + 0x1d40` |
  | `0x27c20` | `bl AaltoOscillator::operator()` |
  | `0x27c24` | `ldr q0, [sp, #0x1040]` |

- The carrier comes back in the buffer at `sp + 0x1040`, which is what `x8` is set to.
- The call is skipped when `w24` is zero (`tbz w24, #0, 0x27d08` at `0x27c08`). `w24` is
  the `AudioContext*` argument, kept in the callee-saved `x24` (`mov x24, x5` at
  `0x22234`).
- `x19` is the voice at `+ 0x350` from `0x2227c` on, and `x22` the `AaltoSynth*` from
  `0x22240` on: neither is written again before the epilogue.
- The oscillator returns three rows of 64 floats through `x8`, which processVoice copies
  to `sp + 0x1040`, `sp + 0x1140` and `sp + 0x1240` (`0x27c24`–`0x27d04`): the carrier,
  the modulator, and the carrier's frequency as modulated. See "The modulation display".
- After the call the 8-row input is read a second time, for the modulation meter; see
  "The modulation meter" and "The modulation display" below.
- The timbre-meter site, `0x2866c`, comes after that stage and the gate's multiply. Every
  call of the function passes through it once: no branch leads into the oscillator stage
  from outside it, over the site, or to `0x28668`–`0x28670`.

**`AaltoSynthView`.**

- `*(view + 8)` is the object that holds the widget collections. `+ 0x210` in it is the
  `Collection<ml::Widget>` that every control with a parameter goes to, the stock
  toggles included (0x5bfd0). `+ 0x218` is the one `addControlLabel` adds its
  `TextLabel`s to (0x59698) and `makeOscWidgets` its three SVG images (0x69c50). A
  collection is one word, the `Tree*`, null until something is added to it. A `Tree` is
  32 bytes, with the first node in key order at `+0`, the end node at `+8` and the node
  count at `+0x10`; a node is 72 bytes, with its left, right and parent links at `+0`,
  `+8` and `+0x10`, its key at `+0x20` and the widget's `unique_ptr` at `+0x40`.
- A widget's `PropertyTree` is at widget `+ 8`.
- Three floats tell the stock code what a toggle looks like, all in grid cells:
  `+ 0x1020` and `+ 0x1024` are the width and the height of its bounds rectangle, and
  `+ 0x1028` is its `size` (0x5bed0–0x5bf18). They measure 0.46, 0.424 and 0.125 in the
  editor host; the first two are not the pixel size of a grid cell. The size of a label
  made by `addControlLabel` is two floats at `+ 0xe98`, and what is added to its
  position two floats at `+ 0xeb0`. The numbers are in `docs/ui-geometry.md`.
- `view + 0x6e8` is the `ml::PopupsLayer`, a base of the view: the constructor builds it
  there (`add x0, x0, #0x6e8` at `0x4f2c0`). At its own `+ 0x5f0`, so at `view + 0xcd8`,
  it keeps a `std::vector<ml::Path>`: the parameters a popup's arrows move it along.
  `makeWidgets` stores the list there (`0x7870c`–`0x78714`) and nothing else in the slice
  writes it. See "The move-list site".
- `ml::Path` is 128 bytes, of which `ml::runtimePath(char const*)` zeroes the first 122:
  the 15 hashes, `size` and `copy` (`0x2778e4`–`0x2778fc`). It leaves the last six bytes
  as it finds them, so two paths made from one text can differ there, and a path is
  compared by `size` and the hashes alone.

**Register liveness** at the hook return points, caller-saved registers only, read before
written:

- after-core, `0x17a670`: none besides the displaced `w9`.
- core-timbre, `0x176750`: `x1`, `x4`, `x8`, plus `w12` and `w13` before the displaced
  store. No vector register.
- timbre-meter, `0x28670`: `x8`, which the displaced add reads. No vector register: the
  first ones the stock code reads after the site are loaded, at `0x28670`.
- am-meter, `0x20180`: `x8`, which the displaced load supplies. No vector register and
  no other caller-saved register is live across the site: the first instruction after
  the resume point is a `cmp`, and the code after that loads or writes every
  caller-saved register before reading it. `x19` (synth), `x27` (table index), `x20`,
  `x23`, `x26` and `x30` are live and are kept or saved by the stub as for the others.
- voice, `0x27c20`: `x8`, and `x0` and `x1` are the call's arguments. `x30` is dead there:
  processVoice saved its return address in its prologue, and the `bl` at `0x27c20` sets
  it afresh.
- params, `0x8454`: none. The displaced load supplies `x19` and `x20`.
- osc-ui, `0x6b7e0`: `x8`, which the displaced load supplies. `x9` is written before it
  is read and the first branch follows its own `cmp`.
- move-list, `0x73328`: none besides `x0` and `x30`, which the entry of a function always
  has live, its only argument and its return address. The stub saves both and restores
  them around its call.

## Corrections to the handoff

1. **`processCore` returns the carrier through `x8` and leaves the modulator in `out`.**
   The handoff says the finished carrier is written to `out`, which would overwrite the
   modulator. It is not. The prologue keeps the result pointer (`mov x19, x8` at
   `0x176568`). The first loop writes the modulator to `out` with `str s18, [x9, x8]` at
   `0x1766d8`, the only store through `out`; `x9` is reassigned at `0x177358`. The carrier
   is the eight 32-byte stores through `x19` at `0x177d4c` to `0x177dcc`, just before the
   epilogue. Both callers agree: `operator()` passes `x8 = sp + 0x1560` (`0x17a61c`) and
   `processVoice` passes `x8 = sp + 0x1040` (`0x27c0c`) and reads the carrier back from
   `[sp + 0x1040]` right after the call (`0x27c24`).

2. **The modulator pitch increment is `in6`.** The handoff's listing of the first loop
   leaves the source "not pinned down". The loop head reads `[x6, x8]` first (`0x176660`)
   and adds a value derived from it to the modulator phase `w12` (`0x176678`).

3. **Where the parameters come from.** The static `buildSynthParameters()` (`0x933c`) is
   called at `0x844c`, in `AaltoSynth::AaltoSynth()`. The constructor then turns each
   description into a parameter with `ml::setParameterInfo` (`0x1b6b3c`,
   `setParameterInfo(ml::ParameterStore&, ml::Path, const ml::PropertyTree&)`) and
   finishes with `ml::setDefaults` (`0x35048`, `setDefaults(ml::ParameterStore&)`).
   `buildSynthParameters` fills the vector at `sp + 0xd8`. The loop runs from `0x8454` to
   `0x84e4`. Each iteration reads the description's `name` value, makes a path from it and
   calls `setParameterInfo(synth + 0x28, path, description)` at `0x84d0`, the `bl`; the
   `add` that makes the argument is at `0x84c8`. `setDefaults(synth + 0x28)` follows at
   `0x84f0`, the `bl` after the `add` at `0x84ec`. The params hook sits at `0x8450`
   because that is between the call that fills the list and the load of its begin and end.

4. **Host parameters.** Host parameters are those with an `automatable` property. Their
   IDs are name hashes, with a collision check.

5. **The osc-ui site is the exit of `makeOscWidgets`, not of `add_unique<SVGImage, …>`.**
   The handoff's `0x6be58` is the epilogue of that callee (`0x6bd94`), which
   `makeOscWidgets()` calls three times early, with `x19` the tree's root node and `x20`
   the new image. The site that sees the whole panel is `0x6b7dc`; see "The osc-ui site".

6. **The floats at `view + 0x1020` and `+ 0x1024` are not the pixel size of a grid cell.**
   They are the width and the height, in cells, of the bounds every stock toggle is
   given, and `+ 0x1028` is the toggle's `size`. The probe measured 0.46, 0.424 and
   0.125 for them (`docs/ui-geometry.md`). A widget's `bounds` are in cells too; the
   pixel scale is applied when the widget is drawn.

7. **`buildSynthParameters` ends with a pass that makes a lock for every lockable
   parameter.** Correction 3 stops at the list of descriptions. Once that list is
   complete, a second pass (`0x19404`–`0x1994c`) walks it: for each description that
   `ml::paramIsLockable` (`0x1645a4`) accepts, at `0x1948c`, it reads the `name` value
   (`0x19508`–`0x19510`) and makes a path of it (`0x1951c`). Then, for each path
   collected, it makes one more description, `<name>/lock`:

   | Property | Value | Made at |
   |---|---|---|
   | `name` | the path as a text, by `toText('/')` | `0x197b4`–`0x197d0` |
   | `real_default` | float 0.0 | `0x197e0`–`0x197f4` |
   | `view_param` | int 1 | `0x19804`–`0x19818` |
   | `units` | text `list` | `0x19828`–`0x19840` |
   | `listitems` | text `off/on` | `0x19850`–`0x19868` |

   The tree is `operator new(0x58)` and `ml::PropertyTree`'s constructor (`0x19874`–
   `0x19884`), appended to the same vector (`0x198a0`–`0x19938`). The `view_param` is
   what keeps a lock from getting a lock of its own: `paramIsLockable` answers false for
   a description that has it. The params hook sits after that pass, at `0x8450`, so the
   three mod parameters get no lock from the plugin; the hook appends the three of
   them itself, in `mod/src/params.cpp`.

   A text `ml::Value` holds `strlen` bytes and no terminator, and `sizeInBytes` is that
   count. `ml::Value::Value(char const*)` calls `strlen` (`0x28892c`), copies just that
   many bytes and, for a long text, allocates just that many (`0x288948`–`0x288988`);
   `ml::Value::Value(ml::TextFragment const&)` uses `lengthInBytes()`, which is `strlen`
   too (`0x27e5e0`–`0x27e5e8`). So for one text the two constructors make the same
   Value, and the stock pass's `name` and the mod's are alike. `getTextValue()`
   (`0x288bc0`) is what adds a terminator, by making a `TextFragment` of the bytes. (The
   fake table of the unit tests, `mod/tests/fake_api.hpp`, stores the terminator and
   counts it; nothing in the mod depends on the difference.)

8. **The popups' arrows step through a list of parameter paths that is literal in
   `makeWidgets`.** See "The move-list site".

## The osc-ui site

Facts about `0x6b7dc` that the panel work depends on. The site was moved here from
`0x6be58` on 2026-12-07.

- The site is the stack-protector load at the single normal exit of
  `AaltoSynthView::makeOscWidgets(ml::Rect)` (`0x689a4`, 13,296 bytes). The code before
  it destroys the function's temporaries, so every widget of the oscillator panel exists
  when it runs.
- `makeWidgets()` is its only caller: `bl` at `0x758b0`, with `x1` the address of a
  24-byte `ml::Rect` in its own frame. `CLAPPlugin<…>::initializeViewIfNeeded`
  (`0x526c8`) calls `makeWidgets` once per plugin instance, guarded by a flag byte at
  `+0x121` (`0x526ec`), and then `connectWidgetsToParameters` (`0x5270c`).
- At the site `x19` is the view and `x20` points to that `ml::Rect`. The prologue sets
  them (`mov x20, x1` at `0x689e8`, `mov x19, x0` at `0x689ec`) and no instruction of
  the normal path writes them again. `x29` is the frame pointer, and `sp` is `x29 − 0x1b60`,
  16-byte aligned.
- The `ml::Rect` is 24 bytes: a vptr, then `x` at `+8`, `y` at `+0xc`, `w` at `+0x10` and
  `h` at `+0x14`, in grid cells. `makeWidgets` copies the four floats from its table of
  sections at `0x2d7010`; the oscillator's is at `0x2d7070`: `Rect(0, 4.5, 3, 2.5)`.
- From the return point `0x6b7e0` the stock code loads the canary into `x9`, compares it
  with `x8` and branches to `__stack_chk_fail` on a mismatch (`0x6b7f0`); otherwise it
  restores the frame and returns (`0x6b7f4`–`0x6b824`). No branch in the slice targets
  `0x6b7dc`–`0x6b824`.
- `0x6be58`, first taken for this site, is the epilogue of
  `ml::Collection<ml::Widget>::add_unique<SVGImage, std::initializer_list<ml::NamedValue>>`
  (`0x6bd94`). `makeOscWidgets()` calls that function three times, at `0x69c64`,
  `0x69dc4` and `0x69f2c`, early and before the rest of the panel exists. There `x19` and
  `x20` are the callee's own values: the root node of the widget tree (`0x6bda8`) and the
  `SVGImage` just allocated (`0x6bde0`).

## The move-list site

Facts about `0x73324` that the popups' `locks` button and arrows depend on. The site was
added on 2026-12-10, after the popups of the three mod parameters showed both greyed out
where a stock toggle's popup shows them enabled.

**The popup.** A control whose `trigger_popup` is set asks `ml::PopupsLayer` for a popup
when it is right-clicked. The popup is one widget, `ml::PopupParamUtils`
(`0x112a24`), named `param_popup`. Its home page has four buttons, `lfo_button`,
`locks_button`, `learn_button` and `number_button`, and its title bar has `back`, `close`,
`move_prev` and `move_next`.

- **`locks`.** `PopupsLayer::sendParamsToPopup` (`0x154f40`) enables a sub-widget of the
  popup whose param extends the popup's parameter only when the processor has a
  description for that path: `ml::findParamDesc` (`0x157a38`) is called at `0x155a68`,
  and `enabled` becomes 0 (`0x155b4c`–`0x155bf0`) or 1 (`0x1562ac`). The lock widget's
  param is `<parameter>/lock`, so the button depends on correction 7. A page button is
  enabled only when its page holds an enabled widget with a param: the lambda `$_0` of
  `PopupParamUtils::handleMessage` (`0x12654c`) writes `enabled` at `+0x126db8` and
  `+0x126e48`.
- **The arrows.** `PopupsLayer::sendMoveEligibility` (`0x15655c`) shows them when the list
  is not empty (`set_prop/show_move_buttons`, `0x1565ec`–`0x1566d8`). It then tells the
  popup, for each of the four categories, whether a neighbour exists:
  `set_prop/movable_<category>` with `lfoable`, `learnable`, `lockable` and `any`
  (`0x1566f4`–`0x156970`). The popup's own `move_category` is `lockable`
  (`0x115244`–`0x115260`).

**The list.** A `std::vector<ml::Path>` of the `ml::PopupsLayer`, which is a base of the
view at `+ 0x6e8`; the vector is at the layer's `+ 0x5f0`, so at `view + 0xcd8`.

- `makeWidgets()` holds 88 parameter names as texts and makes a path of each with
  `ml::runtimePath(char const*)` (`0x7591c`–`0x78690`), one 128-byte path per name, in its
  frame at `sp + 0x580`. Then `operator new(0x2c00)`, which is 88 × 128 (`0x78690`), a copy
  (`0x786a8`–`0x786e0`), and the three pointers go into the vector (`0x7870c`–`0x78714`),
  a buffer found there being freed first (`0x786f0`–`0x78708`).
- The 88 names, in order: `scale_file`; `input/voices`, `drift`, `bend`, `glide`,
  `unison`, `mod`; `seq/host`; `seq/loop`, `trig`, `rate`, `ratio`, `steps`, `offset`,
  `value0` … `value15`, `pw`, `pulse_delay`, `glide`, `value_delay`, `accent`, `range`,
  `quantize`; `lfo/shape`, `noise`, `level`, `freq`; `env1/delay`, `repeat`, `attack`,
  `decay`, `sustain`, `release`, `level`, `xvel`; `env2/` the same eight with `xenv1`
  before the last, so nine; `osc/noise`, `ratio`, `offset`, `index`, `timbre`, `pitch`,
  `waveshape`, `carrier_out`, `mod_out`; `gate/level`, `q`, `decay`, `mode`;
  `delay/input`, `peakfreq`, `drive`, `peakres`, `feedback`, `frequency`, `wet_out`,
  `dry_out`; `filter/mix`, `cutoff`, `q`, `out`; `out/reverb`, `reverb_size`, `pan_x`,
  `pan_y`, `gain`.
- `PopupsLayer::findAdjacentEligibleParam` (`0x157eb8`) reads the vector's pointers on
  every lookup (`0x157ef4`–`0x157ef8`) and needs two paths at least (`0x157f04`). It finds
  the popup's parameter in the list by `size` and hashes (`0x157f8c`–`0x157fc4`), and
  returns nothing when the list does not hold it (`0x157f0c`). From there it steps away,
  around the end of the list (`0x157fdc`–`0x157ff4`). A candidate counts when the
  processor has a description for it (`ml::findParamDesc`, `0x15803c`), it fits the
  category, and a widget with `trigger_popup` opens its popup (`ml::findTriggerWidget`,
  `0x1582cc`). A category other than `any` and `lockable` is read as a property of the
  description (`0x15813c`–`0x1581cc`); `lockable` is `ml::paramIsLockable`
  (`0x158114`–`0x158138`); `any` accepts `lfoable`, `learnable` or `lockable`
  (`0x158054`–`0x15829c`).
- Nothing else in the slice writes the vector. `handlePopupClose` (`0x156d9c`) clears the
  layer's target, the path at `+ 0x118`, the path at `+ 0x608` and the word at `+ 0x688`
  (`0x156eb4`–`0x156f28`): `x8` is `this + 0x98` there, from the pre-indexed store at
  `0x156edc`, so the store to `[x8, #0x5f0]` at `0x156f28` is to `+ 0x688`. `~PopupsLayer`
  (`0x83204`) frees the buffer with operator delete and runs no element destructor
  (`0x83220`–`0x8322c`).

**The site.**

- `0x73324` is the first instruction of `AaltoSynthView::setupWidgets()`. Its prologue
  saves `d11`, `d10`, then `d9`, `d8`, `x28` … `x19`, `x29`, `x30` (`0x73324`–`0x73340`),
  sets `x29 = sp + 0x70` and takes `0x450` bytes (`0x73344`, `0x73348`), and keeps the
  view in `x19` (`0x7334c`).
- `makeWidgets()` is its only caller: `bl` at `0x793a8`, with `x0 = x19` from `0x793a4`.
  It is the last call of `makeWidgets`; the canary check (`0x793ac`–`0x793c0`) and the
  epilogue follow. No branch in the slice targets `0x73324`.
- `makeWidgets` calls `makeOscWidgets` at `0x758b0`, makes the list, and then calls
  `setupWidgets`. The osc-ui hook therefore runs before the list exists, and this site is
  the first place where the list stands.
- At the site `x0` is the view, the function's only argument, and `x30` the return
  address. Every other caller-saved register belongs to `makeWidgets`, which reads none
  of them after the call, and no vector register either.

The constants are in `mod/src/aalto_build.hpp` ("The popups' list of parameters"), and
what the hook does with them is in `mod/src/move_list.hpp`.

## The patcher

What the mod index holds when something is patched into it: how a cord reaches the
oscillator's input rows. Read on the thin slice and measured in the harness on
2026-12-12, on the pristine plugin. The AM and timbre routes take their depth from that
row ("The modulation display").

**The matrix.** The cords are the synthesizer's `patcher_matrix`, a blob of 512 bytes in
the saved state. `AaltoSynth::processBlock` checks that the value is a blob (`cmp w0,
#0x3` at `0x1e4fc`) of at least 0x200 bytes (`cmp w0, #0x200` at `0x1e50c`), and copies
its first 128 bytes into the synthesizer at `+ 0x27c28` with sixteen loads and stores of
8 bytes (`0x1e51c`–`0x1e598`): `x25 = x19 + 0x27bfc` and the first store at `[x25,
#0x2c]`. `processVoice` reads them there as 16 rows of 64 bits: a row is a patcher
source, a bit an inlet, and a cord from source `s` to inlet `d` is bit `64 · s + d` of
the matrix, little-endian in its 8-byte row. The loop at `0x234e8` is one inlet's test:
it walks the rows at a stride of 8 bytes (`add x8, x8, #0x8` at `0x234d8`, `cmp x8,
#0x80` at `0x234e0`), reads the first byte of each (`ldrb w11, [x9, x8]`) and skips the
row when bit 0 is clear (`tbz w11, #0`).

- Setting bit `64 · 15 + 25` in a saved state is a cord from source 15 to inlet 25: with
  it, the index row rises with envelope 2 from 0 to 20.0, and with bit `64 · 14 + 25`
  it rises with envelope 1. So source 15 is envelope 2's output and source 14 envelope
  1's. `tools/harness_cli.py`'s `state_with_cords` sets the bits that way.
- The default state holds four cords: source 0 to inlet 27, source 1 to inlets 6 and 14,
  and source 14 to inlet 30.
- Inlet 25 is the mod index. `kPatcherAmountParams` at `0x459000`, in
  `__DATA_CONST,__const`, maps an inlet to the parameter that holds the amount of a cord
  into it: 45 entries of 16 bytes, an inlet and the name of its `…_p` parameter. Inlets
  22 to 29 are `osc/noise_p`, `osc/ratio_p`, `osc/offset_p`, `osc/index_p`,
  `osc/timbre_p`, `osc/pitch_exp_p`, `osc/pitch_lin_p` and `osc/waveshape_p`; inlet 27 is
  the pitch and inlet 30 `gate/level_p`. Inlets 0, 6 and 14 have no entry.

**The cord's amount.** Measured under the debugger as in "The modulation meter", the
pairs of voice 0 read block by block with the synthesizer's byte at `+ 0x1fc` set to 1:
a cord from envelope 2 (attack, decay 0.02, sustain 1, level 1) to the mod index, the
pairs read at 267 ms where the envelope stands at its full level.

| Index knob | Amount, normalized | Index row |
|---|---|---|
| 0 | 0, 0.25, 0.4, 0.5 | 0.0 |
| 0 | 0.525, 0.55, 0.6, 0.65, 0.7 | 2.0, 4.0, 8.0, 12.0, 16.0 |
| 0 | 0.75, 1 | 20.0 |
| 0.5 | 1, 0.75 | 20.0 |
| 0.5 | 0.6, 0.45, 0.4 | 13.5, 1.5, 0.0 |
| 1 | 1 | 20.0 |

So the row is the knob plus `(2a − 1) · 40` times the level of the source, `a` the
amount's norm, held between 0 and 20. The knob's own range is 0 … 11 (`docs/probe-results.md`);
at the default amount, half, a cord adds nothing; and the row rises with the source as
the source rises: 0.00065 … 0.01487 in the second block of the note and 20.0 … 20.0 by
the twentieth.

**What the oscillator makes of it.** The oscillator's FM takes the row no further than
the full knob. Measured with the probe at 48 kHz and 220 Hz, the row standing at 20:
`in1`, the pitch increment, reads 0.00458333 and `in7`, the FM depth, 0.0504167, which is
11 times `in1`, where 20 times would be 0.0916667.

**What the mod makes of it.** Until 2026-12-12 both routes took their depth from the
knob's stored value, so with the knob at zero and an envelope patched into the mod index
they never ran: the sound with `timbre` on was the sound with it off, bit for bit, and
the timbre pair stayed at the knob's 0 … 0 while the plugin's own needle swept. Now the
voice hook keeps a copy of the plugin's row in the oscillator's entry before the FM gate
can zero the row of the block the oscillator is called with (`keepIndexRow` in
`mod/src/osc_state.cpp`), and each route's hook steps the route's own vactrol through
the plugin's block form over that copy read as the route's mod depth, 0 … 1, once per
voice block, and crossfades by what it wrote for the half of the copy the core call
before it is about to consume (`stepRouteVactrol` and `depthFromIndex` in
`mod/src/dsp.cpp`, "ml::Vactrol").

## The modulation meter

Why the FM gate hands the oscillator a copy of its input block instead of writing into
the plugin's own. Read on the thin slice and measured in the harness on 2026-12-08.

- `AaltoSynth::processVoice` reads the 8-row oscillator input again after the oscillator
  call. From `0x27d28` to `0x28264` it takes the least and the greatest value of the
  eight rows, and of buffers that follow them in the frame, and stores them in the
  voice. Row 3, the index row, is read from `0x27fcc` to `0x28070`; its two values are
  stored by `str d26, [x19, #0x4498]` at `0x28178` and by `str s27, [x19, x9]` with
  `x9 = 0x45bc` at `0x2809c`.
- The pass runs only while the editor is visible. `0x27d14` loads a byte of the voice
  and `0x27d24` skips to `0x2826c` when it is zero. The prologue copies that byte into
  the voice from the synthesizer: `ldrb w8, [x0, #0x1fc]` at `0x22244`, `strb w8,
  [x20, x9]` at `0x22258`. `ml::CLAPPlugin<…>::guiSetParent` (`0x4f180`) and `guiShow`
  (`0x4f238`) write the synthesizer's byte.
- The plugin has a `…/meter` parameter for every knob, `osc/index/meter` among them. The
  modulation display of a knob, the needle that follows whatever is patched into it, is
  drawn from that meter.
- Measured in the harness, with the synthesizer's byte set to 1 by the debugger, the
  index knob at half and nothing modulating it: the floats at `x19 + 0x4498` and
  `x19 + 0x45bc` read 5.5, and 2.75 with the knob at a quarter. Which floats of the
  voice are the index row's was found that way, by what follows the knob, not by
  tracing every store of the pass.

A gate that zeroes the index row in the plugin's block takes the meter down with the
modulation: with FM off the two floats read 0 and the needle stands still, whatever is
patched into the knob. So the gate leaves that block as processVoice filled it and has
the oscillator called with a copy (`gatedInput` in `mod/src/osc_state.cpp`). The
oscillator cannot tell the two apart: it reads the block it is called with once, at the
top of its call, and writes nothing to it ("Structures").

## The modulation display

How a dial of the plugin shows what moves its knob, read on the thin slice and measured
in the harness on 2026-12-08. It is one mechanism for every dial, and the mod feeds two
more signals into it: the timbre route on the timbre dial and the AM route on the
carrier's output-level dial.

**The meters of a voice.** While the editor is open, `AaltoSynth::processVoice` stores
the least and the greatest value of each modulated control signal in the voice: two rows
of 73 floats, one slot per entry of the plugin's table of modulatable parameters. Both
rows are addressed from `x19`, which the function keeps at the voice `+ 0x350` (`0x2227c`):
the least at `x19 + 0x4404 + 4 · index`, the greatest at `x19 + 0x4528 + 4 · index`. From
the voice's start that is `+ 0x4754` and `+ 0x4878`: the two bases are not to be mixed.

- The table is at `0x458650`, in `__DATA_CONST,__const`: 73 entries of 32 bytes, each an
  index, the parameter's name, the name of its meter, and how many voices its dial
  draws. `osc/noise` … `osc/waveshape` are entries 34 to 41, `osc/timbre` 38,
  `osc/pitch` 39; `osc/carrier_out` is 68. The dial of most knobs draws 8 voices, of the
  output levels 1, of the sequencer values none.
- The pass (`0x27d28`–`0x28264`) meters the oscillator's input rows as processVoice laid
  them out: row 0 noise, row 1 ratio, row 2 offset (multiplied by the sample rate), row
  3 index, row 4 timbre and row 7 waveshape. The timbre pair goes to `x19 + 0x449c` and
  `x19 + 0x45c0`: `str d26, [x19, #0x4498]` at `0x28174` holds the index row's least
  and the timbre row's, and `str s27, [x19, x9]` with `x9 = 0x45c0` at `0x2817c` the
  timbre row's greatest.
- The guard is the voice's copy of the synthesizer's byte at `+ 0x1fc`: `ldrb w8, [x20,
  x28]` at `0x27d14`, with `x20` the voice's start, loaded from `[sp + 0xa00]` (`0x247fc`),
  and `x28` = `0x499c` (`0x260e4`). So the byte is at the voice's start `+ 0x499c`, which
  is `x19 + 0x464c`, and the pass is skipped while its bit 0 is clear.
- Measured in the pristine plugin under the debugger: with the timbre knob at 0.6 its
  pair reads 0.6 … 0.6, at 0.25 it reads 0.25 … 0.25.

**The pitch is metered as modulated.** `AaltoOscillator::operator()` returns three rows
through `x8`: the carrier, the modulator, and at `+ 0x200` the carrier's frequency in
cycles per sample with the FM in it (`0x17a7fc`–`0x17a934`). processVoice copies them to
`sp + 0x1040`, `+ 0x1140` and `+ 0x1240`, and meters the third on its own (`0x2835c`–
`0x28494`): each sample clamped to `0x3727c5ac` … 0.5, one cycle in 100,000 samples and
half the sample rate, the least and the greatest then multiplied by the sample rate,
which is the float at `[x27 + 0x220]`. The pair is stored at `x19 + 0x44a0` and `x19 +
0x45c4`. So the pitch dial is drawn in hertz. Measured: 220 … 220 with the index knob at
zero, the row a constant 0.00458333; with the knob at half the row swings from −0.0203
to −0.00845 in the block read, and the pair is 0.48 … 0.48, both ends on the floor of
the clamp because the modulation took the frequency below zero for the whole block.

**The publisher.** After its voices, `AaltoSynth::processBlock` walks the table
(`0x1ffc8`–`0x203e0`). For an entry whose dial draws eight voices (or more than one) it
gathers the pair of each active voice from the same base, `synth + 0x350` and `0x4660` a
voice (`0x1f71c`, `0x20258`–`0x2026c`), and while the editor is open it stores the
array through the `ml::SignalProcessor::PublishedSignal` named after the entry's meter,
`osc/timbre/meter` among them.

For an entry whose dial draws **one** voice the publisher takes a different path
(`0x20148`–`0x20184`): its pair is the least and the greatest of the first and last
samples of the entry's 64-float smoothed parameter signal, at `synth + 0x49e40 + 0x100
* index` (`0x1ffd0`–`0x20178`). `osc/carrier_out` is entry 68 and draws one voice, so
its meter is the carrier output level's smoothed signal, not a voice meter row. The pair
is written to `sp + 0x5c0` and `sp + 0x5c4` (`0x20174`, `0x20178`); `0x2017c` loads the
synth's editor byte and `0x20180` checks it, and while it is 1 the pair is stored
through the `PublishedSignal` named `osc/carrier_out/meter`. Measured in the harness
under the debugger with the editor byte set to 1: the pair glides in over 18 blocks from
0.000434 … 0.027778 at block 0 to 0.5 … 0.5 from block 18 on, the carrier-out knob's
0.5.

**The dial.** `AaltoSynthView::setupWidgets` (`0x73324`) gives every dial whose
parameter the table marks the properties `signal_name_2`, `<param>/meter`, and
`scope_voices` (`0x74648`–`0x74768` and `0x74a90`–`0x74bf0`; `AaltoSynth::
paramScopeVoices` at `0x6044` reads the table). `Dial::setupParams` (`0xdd8f8`) keeps
the name as a `Symbol` at dial `+ 0xaf0`. `Dial::processPublishedSignal` (`0xe0490`)
takes a message of that name and appends its pairs to one ring per voice, and `Dial::draw`
(`0xe1c3c`) draws them through `drawScopeTrace` (`0xe1214`) once a message has come in:
each pair as an arc on the dial between its least and its greatest, one ring per voice.
The timbre dial is wired like the pitch dial, so it shows whatever is in its pair.

**Not `VoiceMeter`.** The plugin has a class of that name, and it is not the dial's
trail: it is the input section's per-voice envelope display. `AaltoSynthView::
makeInputWidgets` makes one widget of it (`operator new(0x2e8)` at `0x5b810`, the
constructor `VoiceMeter::VoiceMeter(std::initializer_list<ml::NamedValue>)` at
`0x5b820` with seven properties, and the add to the widget collection at `0x5b838`).
Its properties are the widget's name, `input/voices` as its `param`, its `bounds`,
`signal_name` `input_envs` (`0x43f67b`), `signal_channels` 8, its `color` and
`indicator`, and `trigger_popup` 0. `VoiceMeter::processPublishedSignal` (`0x14e9c4`)
takes the last 16 floats of the message's array, at most, and stores them at `+ 0x2a0`
for `draw` (`0x14eb74`). So there was nothing of it to reuse for the timbre dial: the
dial's trail is `Dial`'s own, and the mod only feeds it.

**The timbre-meter hook.** The timbre route adds the modulator inside the oscillator, to
the timbre as the oscillator resampled it, and the pass meters the row as it was before
that. So the stock pair is the knob's position, and the dial does not move with the
route. The hook stores the route's own pair over it:

- The core-timbre hook folds each of its blocks, as it leaves it, into the oscillator's
  entry: the least and the greatest of the 64 samples, widened by each block of the
  invocation (`foldTimbreMeter` in `mod/src/core_hooks.cpp`).
- What the route sweeps follows the index row as the patch left it ("The patcher"): with
  the knob at zero and an envelope patched into the mod index the dial moves as the
  envelope opens, each voice on its own, the way the pitch dial moves under FM. Until
  2026-12-12 the route took its depth from the knob's stored value alone, and the pair
  stayed at the knob's 0 … 0.
- The timbre-meter hook, at `0x2866c`, stores that pair into the voice's timbre meter
  through `x19` (`timbreMeter` in the same file). It does so when a pair is waiting and
  the voice's editor byte is set, as the plugin's pass did for the pair it replaces.
- The pair is spent by that hook, stored or not. It belongs to one oscillator invocation:
  no stale pair can be shown in the next, in which the route may not run.
- Nothing else is the mod's. The publisher and the dial are the plugin's own, and the
  plugin's input block is not written ("The modulation meter").

**The carrier-out meter hook.** The AM route multiplies the carrier inside the
oscillator, in `afterCore`, after the core call. The carrier-out dial's stock pair is
the parameter signal the publisher reads before any voice code touches it, so like the
timbre dial it would stand still while the sound swings. The mod feeds it the AM
route's own range:

- `afterCore`, when the AM route runs, folds the least and the greatest magnitude of its
  amplitude factor `(1 − r) + r · mod` over the 64 samples of the block (`foldAmMeter` in
  `mod/src/core_hooks.cpp`), with a sample the route leaves dry counting as factor 1, a
  negative factor at its magnitude and the result held to 0…1. Both core calls of an
  invocation fold into one pair in the oscillator's state entry (`amMeterMin`,
  `amMeterMax`, `amMeterValid`), as the timbre meter does. The voice hook clears
  `amMeterValid` at the start of every invocation (`keepIndexRow`), so a pair belongs to
  one invocation and is only ever read for the block that follows it.
- The am-meter hook, at `0x2017c`, runs in `processBlock`'s publisher for every entry
  whose meter draws one voice, after the publisher has computed that entry's pair into
  `sp + 0x5c0` and before the editor check. For entry 68 only (`amMeter` in the same
  file) it pins each of the synthesizer's eight oscillators in turn, aggregates the AM
  pairs waiting on them into their union — least with least, greatest with greatest —
  and spends every pair, valid or not, so nothing lingers into the next block. It then
  replaces the stock pair by the carrier-out level times that range (least with least,
  greatest with greatest), clamped to 0…1. For every other entry it returns without
  touching anything; with no pair waiting the stock pair stands.
- Two consequences are the design's: the trail is scaled by the carrier-out knob, so at
  the default 0.5 the pair lives in 0…0.5 and moves down from the knob as the mod index
  opens; and because the dial draws one voice while the route runs per voice, the pair
  is the union of the ranges of all sounding voices rather than one voice's.
- Measured in the harness under the debugger with the editor byte set to 1 and the
  carrier-out knob at 0.5: with AM off the pair settles at 0.5 … 0.5; with FM off, AM on
  and the mod index at half it reads 0.0151 … 0.3745 at block 20, 0.1708 … 0.4959 at
  block 25 and 0.0445 … 0.4253 at block 39; at the full index 0.0016 … 0.4698 at block
  20, 0.0021 … 0.4918 at block 25 and 0.0010 … 0.4939 at block 30. At carrier-out 0.25
  the full-index pair is 0.0008 … 0.2349 at block 20 and 0.0010 … 0.2459 at block 25:
  half the carrier-out-knob-at-0.5 pair, as the scaling says.
- The audio path is untouched: the hook changes only the pair in the publisher's frame,
  and the smoothed parameter signal it reads is never written. With AM off, and for
  every other one-voice meter, the pair is bit for bit the publisher's own.

The constants are in `mod/src/aalto_build.hpp` ("The modulation meter of a voice").

## ml::Vactrol

The smoother of the mod's AM and timbre routes is this class, run by the plugin's own
code, the way the plugin runs the one that smooths its FM depth. Each route keeps a
`ml::Vactrol`, laid out as the plugin's (`aalto2mod::Vactrol` in `mod/src/dsp.hpp`),
tunes it by the plugin's `calcCoeffs` for the host's rate (`tuneVactrols` in
`mod/src/osc_state.cpp`) and steps it, once per voice block over the whole index row,
through the plugin's block form (`stepRouteVactrol` in `mod/src/dsp.cpp`, from the
route's own hook in `mod/src/core_hooks.cpp`). What the row is to a route is what it
always was, the route's mod depth, 0 … 1: the mod takes from the plugin how the vactrol
is run, not what it is fed.

Read from scratch on 2026-12-13 with REA on the pristine arm64 slice, its SHA-256
`b8bfe203…9b04`, and measured in the running plugin the same day. An earlier reading,
of 2026-12-11, had the class itself the same, instruction for instruction. It did not
trace the path the oscillator puts its two on, but took that from measurements, and it
described a use of the class by the mod that was wrong. The path is traced below, the
mod follows it in how it runs its own, and the correction is at the end of the section.

**The object.** 32 bytes, eight floats:

| Offset | Member | Set by | What it is |
|---|---|---|---|
| `+0x00` | `rateScale` | the constructor | 1; every rate scales with it |
| `+0x04` | `oneOverRate` | `AaltoOscillator::setSampleRate` | 1 over the rate tuned for |
| `+0x08` | `coefUp` | `calcCoeffs` | the rise's one-pole coefficient |
| `+0x0c` | `coefDown` | `calcCoeffs` | the release's, while the cell is lit |
| `+0x10` | `coefScale` | `calcCoeffs` | the release's, in the dark |
| `+0x14` | `level` | `calcCoeffs` | 0.5, where the release begins to slow |
| `+0x18` | `two` | `calcCoeffs` | 2.0 |
| `+0x1c` | `y` | the step | the value |

**The functions.**

| Address | As the symbol table names it |
|---|---|
| `0x166d0c` | `ml::Vactrol::Vactrol()`, `C2` |
| `0x166d20` | `ml::Vactrol::Vactrol()`, `C1`: the same three stores, at an address of its own |
| `0x166d34`, `0x166d38` | `ml::Vactrol::~Vactrol()`, `D2` and `D1`: a `ret` |
| `0x166d3c` | `ml::Vactrol::calcCoeffs()` |
| `0x166e0c` | `ml::Vactrol::clear()` |
| `0x166e14` | `ml::Vactrol::process(float)` |
| `0x166e80` | `ml::Vactrol::operator()(ml::SignalBlockArrayBase<float, -1> const&)` |

- The constructor is three stores, the same in both of its symbols: `stp xzr, xzr,
  [x0, #0x8]`, which zeroes `coefUp` to `level`; `str xzr, [x0, #0x18]`, which zeroes
  `two` and `y`; and `mov w8, #0x3f800000; str w8, [x0]`, which stores 1.0 in
  `rateScale`. It does not write `oneOverRate`.
- `clear` is `str wzr, [x0, #0x1c]`: the value alone. `AaltoOscillator::clear()`
  (`0x1764b0`) writes its object up to `+0xdc` and nothing from `+0xe0` on, so an
  oscillator that is cleared keeps both its vactrols' values; the synthesizer clears
  every voice's oscillator right after tuning it (`bl 0x1764b0` at `0x1e3dc`).
- `calcCoeffs` reads `rateScale` and `oneOverRate`, calls `sinf` three times, and writes
  the three coefficients, `level` and `two`; no other member. With `r` for `rateScale`
  and `w` for `oneOverRate`:

  ```
  coefUp    = sinf(2pi · (0.16 / (1e-4 + 1e-4 · r)) · w)
  coefDown  = sinf(2pi · (0.16 / (5e-4 + 0.01 · r)) · w)
  coefScale = sinf(2pi · (0.16 / (r + 0.05)) · w)
  level = 0.5, two = 2.0
  ```

  The first two are made as one pair: `fmla.2s v1, v0, v3[0]` at `0x166d6c`, `fdiv.2s`
  at `0x166d7c`, `fmul.2s` with 2π at `0x166d8c` and with `oneOverRate` at `0x166d90`,
  then `mov s0, v0[1]; bl 0x2cc6f8` for the release at `0x166d98`–`0x166d9c` and the
  same for the rise at `0x166da4`–`0x166da8`, and `str d0, [x19, #0x8]`. The constants:
  `{1e-4, 0.01}` at `0x3fa6b0`, `{1e-4, 5e-4}` at `0x3fa6b8`, `{0.5, 2.0}` at
  `0x3fa6c0`, stored by `stur d0, [x19, #0x14]` at `0x166df4`; `0x3e23d70a` is 0.16,
  `0x3d4ccccd` 0.05 and `0x40c90fdb` 2π. `0x2cc6f8` is a `__stubs` entry whose lazy
  pointer at `0x4a1820` binds `libSystem/_sinf`. At `rateScale` 1 the three cutoffs
  are 800 Hz, 15.2 Hz and 0.152 Hz.
- The step, one sample, in `process` and, inlined, at each turn of the block form's
  loop:

  ```
  d    = x - y
  dir  = d < 0 ? -1 : 1
  dark = clamp((level - y) · two, 0, 1)
  fall = coefDown · (1 - dark) + coefScale · dark
  k    = 0.5 · ((1 - dir) · fall + coefUp · (dir + 1))
  y    = k · d + y
  ```

  A rise always takes `coefUp`. A fall is `coefDown` while `y` is at or above `level`,
  0.5, `coefScale` at or below zero, and a blend between. **The bend is at 0.5 in the
  vactrol's own units, whatever they are**: fed the index row, 0 … 20, it is where the
  release begins to slow. In `process` (`0x166e14`–`0x166e7c`): `fsub s0, s0, s1` and
  `fcmp s0, #0.0`, `fcsel s4, s4, s3, mi` for `dir`; `fsub s5, s5, s1`, `fmul s2, s5,
  s2`, `fcmp s2, s3; fcsel s5, s3, s2, gt` and `fcmp s2, #0.0; movi d2, #0; fcsel s2,
  s2, s5, mi` for `dark` (`movi d2` zeroes `s2` alone: `s3` is the low half of another
  register, and is still 1.0); `fmul s2, s6, s2` and `fmadd s2, s6, s5, s2` for `fall`;
  `fmadd s2, s5, s2, s3` and `fmul s2, s2, s3` for `k`; `fmadd s0, s2, s0, s1; str
  s0, [x0, #0x1c]`. The three `fmadd` fuse.
- `process(float)` is dead code in this build: nothing in the slice branches to it or
  takes its address (the table below). It is the step in its clearest form, and the two
  were compared: called both by address in the pristine binary, the block form returns
  what 64 calls of `process` return, bit for bit, and leaves the object the same, over
  384 values (a row of 11 from zero, a ramp to 20, zeros from 11, two mixed rows, and
  zeros from a denormal).
- The block form takes `x0` = the object and `x1` = the 64 input floats, and returns 64
  floats, 256 bytes, through the hidden pointer in `x8`. It zeroes them with eight
  `stp q0, q0` stores (`0x166e88`–`0x166ea4`), so that address has to be 16 bytes
  aligned; it loads the coefficients once (`0x166ea8`–`0x166ec0`); and it loops `x9`
  from 0 to `0xfc` by 4 (`0x166ec4`–`0x166f20`), each time reading `[x1, x9]`, taking
  the step, and storing `y` to the object (`0x166f10`) and the output sample to
  `[x8, x9]` (`0x166f14`). So the output is `y` after each step, the first sample
  being one step into the row.
- Who reaches what, over the whole of `__text` (`0x5f78`, `0x2c5b80` bytes): every `b`
  and `bl` to it, every `adrp`+`add` that makes its address, and every 4- or 8-byte
  literal of it in the slice. The only literals are the symbol table's, outside
  `__text`.

  | Function | Branches to it | Address-takings |
  |---|---|---|
  | the constructor `C2`, `0x166d0c` | none | none |
  | the constructor `C1`, `0x166d20` | 2: `0x33778` and `0x33780`, both in the oscillator's constructor | none |
  | `calcCoeffs` | 2: `bl` at `0x17648c` and a tail `b` at `0x1764ac`, both in `AaltoOscillator::setSampleRate` | none |
  | `clear` | none | none |
  | `process` | none | none |
  | the block form | 2: `0x177f70` and `0x178160`, both in `AaltoOscillator::operator()` | none |
  | `AaltoOscillator::setSampleRate`, `0x176370` | 1: `0x1e3d4` | none |
  | `AaltoOscillator::clear`, `0x1764b0` | 1: `0x1e3dc` | none |
  | `AaltoOscillator::operator()`, `0x177dfc` | 1: `0x27c20` | none |

  The oscillator is the only code that reaches any of these by a call, and only at
  the places named.
- `ml::VactrolGR` (`0x168c10` on) is the gate's: `AaltoGate::setSampleRate` (`0x17155c`)
  sets its decay and its attack floor (`0x171620`, `0x171630`) and `AaltoGate::operator()`
  (`0x17181c`) steps it (`0x171a6c`). The mod does not use it.

**The path the oscillator puts its two on.** In `aalto::AaltoOscillator`, `AaltoSynth`
constructing and tuning it:

1. **Where.** Its constructor (`0x336a4`) constructs one at `this + 0xe0` and one at
   `this + 0x100` (`bl 0x166d20` at `0x33778` and `0x33780`).
2. **Tuning.** `AaltoSynth::setSampleRate(double)` (`0x1df50`) keeps the rate it is
   given as a float (`fcvt s8, d0` at `0x1df7c`) and hands that same `s8` to the LFO,
   the two envelopes and the oscillator of every voice (`fmov s0, s8` at `0x1e378`,
   `0x1e3b8`, `0x1e3c4` and `0x1e3d0`, the last followed by `bl 0x176370` at
   `0x1e3d4`). So the oscillator is told the host's rate.
   `AaltoOscillator::setSampleRate(float)` (`0x176370`) makes `s10 = 1 / sr` (`fdiv
   s10, s11, s0` at `0x1763a8`), stores it at `+0xe4` and calls `calcCoeffs` on the
   vactrol at `+0xe0` (`0x176484`, `0x17648c`), then stores it at `+0x104` and
   tail-calls `calcCoeffs` on the one at `+0x100` (`0x176490`, `0x1764ac`). It also
   keeps `sr` at `+0x120`. So each is tuned for the host's rate and for nothing else;
   `rateScale` stays at 1.
3. **What they are fed.** `AaltoSynth::processVoice` writes row 3, the index, into the
   oscillator's input block at `sp + 0x2040`…`0x213f`, held between 0 and 20 (`fmov.4s
   v25, #20.0` at `0x27744`, the `fmax`/`fmin` pairs from `0x27748`, the stores
   `0x277c4`–`0x27800`), and row 4, the timbre, at `sp + 0x2140`.
   These are the knob's units: the index row reads 11 at the full knob, and as much as
   20 from a cord ("The patcher").
4. **When they run.** `AaltoOscillator::operator()` (`0x177dfc`) is called once per
   voice block of 64 host samples (`0x27c20`), and before its first call of
   `processCore` it runs each vactrol once over a whole row, through the block form:
   the timbre row, bytes `0x400`…`0x4ff` of the block, is copied to `sp + 0x1e60`
   (`0x177f38`–`0x177f54`) and given to the vactrol at `this + 0x100`, its result at
   `sp + 0x1b60` (`0x177f58`–`0x177f70`); the index row, bytes `0x300`…`0x3ff`, is
   copied to the same place (`0x1780e4`–`0x178140`) and given to the one at
   `this + 0xe0`, its result at `sp + 0x1960` (`0x178144`–`0x178160`). So a vactrol
   takes 64 steps to a voice block, one per host sample, on the row as it stands, with
   nothing done to it on the way.
5. **What is made of the index one's output.** The 64 values at `sp + 0x1960` are held
   at zero from below (`fmax` with `v0`, zeroed at `0x178528`; `0x1786c8`–`0x178760`)
   and at a ceiling from above (`fmin` with `v25`, set to 11.0 at `0x1787a0`;
   `0x1787c8`–`0x1787f8`). The ceiling is made from `0x178524` to `0x1787c4` as
   `(F − m) / f` held between 0 and 11, with the 11 from `fmov v25, #11.0` at
   `0x1787a0`: `F` is one lane of a row, splatted (`dup v1, v0[0]` at `0x178524`);
   `m` and `f` are two rows made just before from the block's pitch rows, at
   `sp + 0x4e0`…`0x5df` and `sp + 0x660`…`0x75f`, the pitch increments being clamped
   on the way (`0x178338`–`0x178520`, to bounds that are multiples of 1/sr). Which
   lanes are paired with which was not followed; what matters here is the 11: the
   oscillator's FM depth never passes the full knob. From there to `in7` is the rest
   of `operator()` (`0x178800` on: the shaper's tables, not followed sample by
   sample); measured with the probe ("The patcher"), with the row standing at 20 and
   the carrier at 220 Hz, `in7` is 11 times `in1`, the pitch increment, and it is held
   for two core samples.
6. **What is made of the timbre one's output.** The 64 values at `sp + 0x1b60` are
   read in pairs (`ld1r {vN.2s}`, `x19 = sp + 0x1b60` at `0x179200`–`0x179204`) and
   stored into `in2` at `sp + 0x1260` (from `str q16, [sp, #0x1260]` at `0x17942c` and
   `str d18, [sp, #0x1268]` at `0x179444` on): nothing but loads and stores on the way,
   so no clamp, and each value held for two core samples.
7. **The core calls.** `processCore` is called at `0x17a668` (the after-core site
   follows it) and a second time through `tbnz w24, #0, 0x178f40` at `0x17a6dc`: two
   core calls to a voice block, 32 host samples each, after both vactrols have run.

In short: tuned for the host's rate, stepped once per host sample over the whole row,
fed the row in the knob's units, and read back as the depth in the same units. For the
index one nothing cuts the output off at the bottom, and the only ceiling is the full
knob.

- For the index knob the vactrol is the second of two smoothings. Measured with FM on,
  so that the gate is open and the oscillator gets the plugin's own row: when the knob
  moves, `processVoice` moves row 3 to the new value along a straight line in 24 ms,
  0.6111 of the full 11 per 64-sample block at 48 kHz, as fast up as down; the vactrol
  then lags that line, at 0.997 of full after the first block of a fall, where the row
  is at 0.944, and at 0.834 after the eighth, where the row is at 0.556.
- `osc/fm` is the mod's own parameter ("Hosting facts"): the pristine plugin has no FM
  toggle. With the mod's gate disabled for one run, switching `osc/fm` left row 3 at
  the index knob and `in7` at full, for the eight blocks watched. What the mod's FM
  toggle lets the oscillator hear is the vactrol alone, letting a step down.

**Measured.** The oscillator's own first vactrol, read from the running plugin at
`+0xe4` to `+0xf0`; its second is the same. A float transcription of `calcCoeffs`
(`fakeVactrolCalcCoeffs` in `mod/tests/fake_api.hpp`) returns every value of the table
bit for bit, and the transcription of the step the tables after it.

| Host | `oneOverRate` | `coefUp` | `coefDown` | `coefScale` |
|---|---|---|---|---|
| 44.1 kHz | 2.26757365e-05 | 0.113734052 | 0.00217105914 | 2.17106081e-05 |
| 48 kHz | 2.08333331e-05 | 0.104528464 | 0.00199466082 | 1.99466213e-05 |
| 96 kHz | 1.04166666e-05 | 0.0523359589 | 0.000997330993 | 9.97331063e-06 |

The block form on a row of one value, the times those of the 48 kHz tuning, 48,000
steps a second; at any other rate the same steps are the same time, since the
coefficients come from the rate. It is the same code and the same tuning on two inputs:
the index as it stands, which is what the oscillator's vactrol is fed, and the mod
depth, 0 … 1, which is what a route's is fed. The second tables are those the unit
tests hold (`mod/tests/dsp_tests.cpp`).

In the oscillator's units, fed the index row as it stands. A rise from zero toward the
full knob, 11, the sample counted from one:

| Sample | Time | Value | Of the full knob |
|---|---|---|---|
| 1 | 0.02 ms | 1.14981306 | 10 % |
| 10 | 0.21 ms | 7.35321188 | 67 % |
| 20 | 0.42 ms | 9.79099369 | 89 % |
| 21 | 0.44 ms | 9.91736889 | 90 % |
| 42 | 0.88 ms | 10.893446 | 99 % |
| 64 | 1.33 ms | 10.9906092 | 99.9 % |
| 128 | 2.67 ms | 10.9999914 | |
| 133 | 2.77 ms | 10.9999962 | where it comes to rest |

A release from there toward zero, the last sample of each block, a block being 1.33 ms:

| Block | Time | Value | Under the full knob |
|---|---|---|---|
| 0 | 1.33 ms | 9.68045902 | 1.1 dB |
| 10 | 14.7 ms | 2.69730186 | 12.2 dB |
| 18 | 25.3 ms | 0.970411777 | 21.1 dB |
| 24 | 33.3 ms | 0.453001499 | 27.7 dB |
| 40 | 54.7 ms | 0.157651275 | 36.9 dB |
| 54 | 73.3 ms | 0.0997022614 | 40.9 dB |
| 100 | 134.7 ms | 0.0442180485 | 47.9 dB |
| 336 | 449.3 ms | 0.0099813547 | 60.8 dB |
| 1,000 | 1.33 s | 0.00200790586 | 74.8 dB |
| 2,000 | 2.67 s | 0.000435373222 | 88.1 dB |

The same release, read sample by sample where it crosses the round levels:

| Level | First sample under it, the oscillator's units | Time | Under the full knob |
|---|---|---|---|
| 1 | 1,201 | 25.0 ms | 20.8 dB |
| 0.5 | 1,549 | 32.3 ms | 26.8 dB |
| 0.25 | 2,047 | 42.6 ms | 32.9 dB |
| 0.1 | 3,513 | 73.2 ms | 40.8 dB |
| 0.05 | 5,867 | 122.2 ms | 46.8 dB |
| 0.01 | 21,537 | 448.7 ms | 60.8 dB |
| 0.001 | 91,287 | 1.90 s | 80.8 dB |
| 0.0001 | 198,650 | 4.14 s | 100.8 dB |

In a route's units, fed the mod depth, 0 … 1, which is what the tables of the unit
tests hold. A rise from zero toward the full depth, the sample counted from one:

| Sample | Time | Value | Of the full depth |
|---|---|---|---|
| 1 | 0.02 ms | 0.104528464 | 10 % |
| 10 | 0.21 ms | 0.66847378 | 67 % |
| 20 | 0.42 ms | 0.890090406 | 89 % |
| 21 | 0.44 ms | 0.901579082 | 90 % |
| 42 | 0.88 ms | 0.990313292 | 99 % |
| 64 | 1.33 ms | 0.999146283 | 99.9 % |
| 128 | 2.67 ms | 0.999999285 | |
| 136 | 2.83 ms | 0.999999762 | where it comes to rest |

A release from there toward zero, the last sample of each block:

| Block | Time | Value | Under the full depth |
|---|---|---|---|
| 0 | 1.33 ms | 0.880041897 | 1.1 dB |
| 2 | 4.0 ms | 0.681569159 | 3.3 dB |
| 5 | 8.0 ms | 0.465695918 | 6.6 dB |
| 10 | 14.7 ms | 0.291476786 | 10.7 dB |
| 18 | 25.3 ms | 0.181805432 | 14.8 dB |
| 24 | 33.3 ms | 0.141520992 | 17.0 dB |
| 36 | 49.3 ms | 0.0977212861 | 20.2 dB |
| 40 | 54.7 ms | 0.0884985626 | 21.1 dB |
| 100 | 134.7 ms | 0.0357593447 | 28.9 dB |
| 336 | 449.3 ms | 0.00930956285 | 40.6 dB |
| 1,000 | 1.33 s | 0.00194210233 | 54.2 dB |
| 2,000 | 2.67 s | 0.000424202182 | 67.4 dB |

| Level | First sample under it, a route's units | Time | Under the full depth |
|---|---|---|---|
| 0.5 | 348 | 7.25 ms | 6.0 dB |
| 0.25 | 846 | 17.6 ms | 12.0 dB |
| 0.1 | 2,312 | 48.2 ms | 20.0 dB |
| 0.05 | 4,666 | 97.2 ms | 26.0 dB |
| 0.01 | 20,336 | 424 ms | 40.0 dB |
| 0.001 | 90,087 | 1.88 s | 60.0 dB |
| 0.0001 | 197,449 | 4.11 s | 80.0 dB |

The two differ only in where the release meets its bend, the value 0.5 in the vactrol's
own units: 27 dB down for the oscillator, 6 dB down for a route. Above the bend both
fall at `coefDown`; below it a step depends on the value alone, and both walk the same
path, every crossing of the route's coming 1,200 or 1,201 samples, 25.0 ms, before the
oscillator's. So a route is 20 dB down at 48 ms and 40 dB at 424, where the oscillator's
FM depth is 21 dB down at 25 ms, 41 dB at 73 and 61 dB at 449.

And it never ends. The last step that still changes the value is the 4,400,013th in the
oscillator's units and the 4,398,812th in a route's, 91.7 and 91.6 s after the
switch-off, and both leave 3.512494731e-41: there the change a step makes, a
fifty-thousandth of the value, is half the least a float can hold, and rounds away;
every step after that returns the value as it was. The plugin never makes it zero. In
a route the crossfade's factor, `(1 − r) + r · mod`, is exactly 1 again from the
707,715th sample on, 14.7 s, for a modulator between −8 and 1; the rendered audio is
the dry one earlier still (below).

The oscillator's own vactrol, the block form, watched through the mod's FM gate at
48 kHz with the probe (`AALTO2MOD_PROBE_BUFFERS=in7`, the index knob full): `in7` at the
end of each of a voice's core calls after the switch, its last sample over its settled
50.416648. A core call is 32 host samples:

| Core call | gate closed | gate opened |
|---|---|---|
| 1 | 0.938106 | 0.970782 |
| 2 | 0.880042 | 0.999147 |
| 3 | 0.825572 | 0.999975 |
| 4 | 0.774474 | 0.9999996 |
| 5 | 0.726539 | |
| 6 | 0.681570 | |

The second call of the fall is the block form at 64 steps, the fourth at 128. In the
first call after either switch all 32 even pairs of `in7` are equal: each value is held
for two core samples. `in2` is held in pairs the same way.

**In time.** At `rateScale` 1, the same at every host rate: a rise is 63 % done in
0.21 ms, 90 % in 0.44 ms and 99 % in 0.88 ms, and at rest in under 3 ms, in either
units. A release slows all the while. In the oscillator's units it is 21 dB down in
25.0 ms, 27 dB in 32.3, 41 dB in 73.2, 61 dB in 449 and 101 dB in 4.14 s; in a
route's, from the full depth, half done in 7.25 ms, 20 dB down in 48.2 ms, 40 dB in
424 and 60 dB in 1.88 s.

**What the mod does with it.** A route is run the way the oscillator runs its FM
depth, and in the route's own hook, so that the vactrol stays in the AM and the timbre
path:

- The voice hook reads the oscillator's `oneOverRate` from its FM vactrol (`+0xe4`,
  `kOscVactrolOneOverRate`) and gives it, undivided, to both routes' vactrols through
  the plugin's `calcCoeffs` (`tuneVactrols`). So they hold the coefficients of the
  table above.
- The voice hook also keeps the plugin's index row, whole, in the oscillator's entry
  before the FM gate zeroes the row of the block (`keepIndexRow`), and puts both
  routes back to the first core call of the invocation.
- The AM route, in the after-core hook, and the timbre route, in the core-timbre hook,
  each take their half of the row for the core call before them. The first time in an
  invocation that the route has something to run — its toggle on and the row above
  zero, or its vactrol not at zero — it steps its vactrol once, through the block form,
  over the whole row, zeros where the toggle is off; and each of the two core calls
  then reads its half of what it wrote, one value to two core samples
  (`nextRouteHalf` in `mod/src/core_hooks.cpp`).
- What the vactrol is fed is the row as a route has always read it, its mod depth:
  `depthFromIndex`, the index over the full knob and held at 0 … 1
  (`mod/src/dsp.cpp`). Half the knob is half depth, and a cord that drives the index
  to 20 sweeps no further than the knob's 11. The 0 … 11 of the index is the FM's
  scale, the one the oscillator's own vactrol works in; a ring modulation and a fold
  amount have a depth of 0 … 1. Nothing is cut off at the bottom, as in the plugin.
- The crossfade factor is the vactrol's value as it stands, 0 … 1.

So for one index row a route's vactrol holds what the plugin's own vactrol code holds
on the depth of that row, sample for sample: the same step, the same tuning, taken
once per host sample, in the route's own hook. Measured in the running plugin on
2026-12-13, with a diagnostic dump: a copy of the tree outside the repository, never
the tree itself, built with a dump switched on by `AALTO2MOD_DIAG`. It wrote one
record per oscillator invocation, after its second core call: the oscillator's two
vactrols, the two blocks in its frame at `sp + 0x1960` and `sp + 0x1b60`, the two
routes' vactrols and stepped blocks, the index row and the knobs. The records were
then replayed: the plugin's own `calcCoeffs` and block form, called by address in the
pristine binary, tuned for the rate each record carries and run over the recorded
index row as each route reads it, from the invocations in which the route stepped.
Compared bit for bit, record by record, over four voices:

| Scenario | Invocations | The replay against what each route's vactrol and block held |
|---|---|---|
| 48 kHz, 3 s; FM, AM and timbre_mod on, the index knob full; all three switched off at 0.5 s | 8,398 | identical in every one |
| 44.1 kHz, 1.5 s, the same | 4,136 | identical in every one |
| 96 kHz, 1.5 s, the same | 9,004 | identical in every one |
| envelope 2 patched into the mod index at the full amount, so that the row rises to 20 | 3,004 | identical in every one |
| the index knob moved in a held note, 11, then 2.2, then 0 | 4,504 | identical in every one |
| a control: AM off at 0.3 s, FM off at 0.6 s | 4,504 | identical in every one |

33,550 records, none different, and the rates of every recorded vactrol the plugin's
for the rate of its record. The same replay of the oscillator's own FM vactrol — on
the row as it stands while FM is on, on zeros once the gate is closed — returned its
recorded object and the block in its frame in every record as well: so the recording
holds the rows the oscillator was given, and the routes read exactly those.

From the rendered audio, at 48 kHz with FM off and the index knob full, measured
without the diagnostic (`tools/test_dsp.py`):

- With the modulator standing still, the AM route's depth at the end of each of the
  six core calls after its switch-off, and at the end of blocks 7, 18, 24, 54, 100 and
  336 after it, is the vactrol's own value, to within a per cent.
- What is left of a route after its switch-off, under the dry sound's peak: AM 14 dB
  under it 50 ms after the switch, 27 dB under after 200 ms and 44 dB under after a
  second; timbre, its knob at the bottom of its range, 3, 10 and 25 dB under, the
  sweep passing through waveforms of its own. In the second after the switch 36 dB
  under, in the fifth 69; timbre 17 and 49.
- What is left stops reaching the output once it is under a bit of it: from 12.6 s
  after the switch a render with AM switched off is the render with it off all along,
  bit for bit (the last frame that differs is 12.602 s after the switch), and from
  15.0 s for timbre (14.995 s). The route goes on stepping its vactrol all the same.

How a route came to be run this way. What it is fed, the depth `index / 11`, and what
its vactrol's value is used for, the crossfade factor, are what they were before
2026-12-13. Two things around them were otherwise then, and were replaced that day so
that the vactrol is the plugin's own, run as the plugin runs it:

- It stepped the vactrol once per core sample through `process(float)`, with
  `oneOverRate / kCoreCallsPerVoiceBlock`, where the oscillator steps its once per host
  sample through the block form, tuned for the host's rate.
- It clamped the input, and made the vactrol exactly zero below 1e-6, so that a route
  was exactly dry 8.9 s after a switch-off. The plugin never cuts one off.

For some hours on 2026-12-13 the routes were fed the index row as it stands, in the
oscillator's 0 … 11, their vactrols' output divided by 11 for the crossfade, to have
their release be the FM's: 21 dB down in 25 ms. That was undone the same day. The
depth of AM and timbre is not the FM's, and the curve the routes had is kept — half
done in 7 ms, 20 dB down in 48 ms — with the step and the tuning of the plugin's.

## How the values were checked

Checked against the binary named above on 2026-12-06, all read-only:

- Both hashes, and the offsets and sizes of the slices.
- The header flags, the segment protections, the end of the load commands, the start of
  `__text`, and the 3,712 zero bytes of the cave.
- The word at each of the five hook sites and at `0x17665c`, the site first taken for
  the FM gate, the function that holds each site, and that each return point is the site
  plus four.
- The symbol at each of the twelve function addresses, and the `__stubs` entry of the
  thirteenth.
- Every offset in "Structures" in the plugin's own code, except the two floats at
  `view + 0x1020` and `+ 0x1024`, which were re-derived on 2026-12-08 (the block dated
  that day below).
- The sizes and member offsets in "Object layouts", in the plugin's own code, except
  `copy` at 121.
- The five path hashes, by recomputing them.
- Corrections 1 to 3, in the disassembly.

The commands. `objdump` ignores `--start-address` and `--disassemble-symbols` on a
universal file, so the arm64 slice is piped to it through stdin, which writes nothing to
disk:

```sh
thin() { python3 -I -c 'import sys; d = open("Aalto 2", "rb").read(); sys.stdout.buffer.write(d[0x9a8000:0x9a8000+8926848])'; }
thin | objdump -d --start-address=0x27c0c --stop-address=0x27c28 -
nm -arch arm64 -n "Aalto 2" | c++filt | grep '^00000000002778cc'
```

Words are read straight from the file: the arm64 slice starts at `0x9a8000`, and an
address is the offset within the slice.

Not re-derived for this file, and carried over from the planning research: `copy` at 121
in `ml::Path`, the register-liveness entries other than osc-ui's, the calling convention
notes, and correction 4.

Re-checked on 2026-12-07 for the osc-ui hook, read-only, on the thin slice:

- The word at `0x6b7dc`, the instructions around it, that no branch in the slice targets
  `0x6b7dc`–`0x6b824`, and which instructions of `makeOscWidgets` write `x19`, `x20`,
  `x29` and `sp`.
- The layout of `ml::Rect`, of a collection's tree and its nodes, and of a widget's
  `PropertyTree`, in the plugin's constructors, accessors and loops.
- The three floats a stock toggle is made from, and how `ToggleButton::draw` uses
  `bounds` and `size`.

Measured the same day by the probe in the SDK's `editorhost` sample
(`docs/ui-geometry.md`): the section rectangle, the bounds of the two labels and of the
seven stock toggles, and the three view floats, which settle what `+ 0x1020` and
`+ 0x1024` are.

Re-checked on 2026-12-08, read-only, on the thin slice:

- `0x84c8` and `0x84ec` are `add x0, x28, #0x28`, and `0x84d0` and `0x84f0` are the `bl`
  that call `setParameterInfo` and `setDefaults`.
- The two floats at `view + 0x1020` and `+ 0x1024` are read by the four stock toggle
  call sites, with `ldr s, [x19, #0x1020]` and `ldr s, [x19, #0x1024]`, at
  `0x5bed0`/`0x5bed8`, `0x5e6c8`/`0x5e6d4`, `0x5e90c`/`0x5e918` and `0x5f1ac`/`0x5f1b8`.
  They are the size in cells of the stock click rectangle, 0.46 by 0.424, not the pixel
  size of a grid cell (correction 6).

Re-checked the same day for the three toggles, read-only, on the thin slice:

- The stock toggle call site in `makeInputWidgets` (0x5bed0–0x5c01c): the five
  properties in the order `bounds`, `size`, `color`, `indicator`, `param`; `x0` =
  `*(view + 8) + 0x210`, `x1` = the widget's name (`"input-unison"`, 0x5be5c), `x2` =
  the first `NamedValue`, `w3` = 5; and the five Values destroyed last to first after
  the call.
- The body of `addControlLabel` (0x59418): it reads of the `Vec2` only the pair at +8,
  it takes the label's `text_size` from `view + 0xea0` (0x595a0), it adds the floats at
  `view + 0xeb0` to the point (0x59564, 0x59578), and it adds its `TextLabel` to the
  collection at `*(view + 8) + 0x218` (0x59698).
- The vtable of `ml::Vec2` (`__ZTVN2ml4Vec2E` at 0x486e48; its first function the
  destructor at 0x1ad738, a bare `ret`) and where the stock label call sites store the
  vptr: `makeInputWidgets` at 0x5bb04, 0x5be14 and 0x5be18, `makeOscWidgets` at 0x69f70,
  0x6ab0c and 0x6ab10.
- What lies at +0x10 of a `Vec2` is not known. `makeInputWidgets` zeroes the eight bytes
  before each of its two calls of `addControlLabel` (0x5be10, 0x5c028), while
  `makeOscWidgets` stores `lev.w` and `lev.h` there in the points it hands
  `addControlLabel` and `addLineLight` (0x6aaf8–0x6ab08), and `ml::Line`'s constructor
  copies 16 bytes from +8 of each point (0xed390). Nothing the mod calls reads them.

Re-checked the same day for the modulation meter, read-only, on the thin slice, and
measured in the harness under the debugger:

- The six instructions from `0x27c0c` to `0x27c24`, and that `tbz w24` at `0x27c08`
  skips the call.
- Every read `AaltoOscillator::operator()` makes of the block it is called with: 96
  loads of 128 bits, 32 through `x1` and 64 through `x21`, from `0x177e58` to
  `0x17822c`. They cover all 128 sixteen-byte pieces of the 0x800 bytes, and nothing is
  stored through either register. `x21` gets another value at `0x178770`, and the two
  later loads through `x1` (0x179044, 0x179080) follow its own reassignment at
  `0x179034`.
- That the metering pass reads row 3 at `0x27fcc`–`0x28070`, that its guard is at
  `0x27d24`, and where the prologue copies the synthesizer's byte (`0x22244`,
  `0x22258`).
- 84 floats of a voice, from `x19 + 0x448c`, read at the 3,001st call of the voice hook,
  in two builds: commit `d345ef3`, whose gate zeroed the row in the plugin's block, and
  `a828838`, the one with the copy. With FM on all 84 are equal. With FM off exactly two
  differ, the index row's: 0 in the first build and the knob's value in the second.

Re-checked the same day for the modulation display, read-only, on the thin slice:

- The word at `0x2866c` and the two around it; that no branch in the slice targets
  `0x28668`–`0x28670`, leads into the oscillator stage of `processVoice` from outside it,
  or jumps over the site; and that the first register the stock code reads after the site
  is `x8`, through the displaced add, the next vector registers being loaded at `0x28670`.
- That `x19` and `x22` are written once each in `processVoice`, at `0x2227c` and
  `0x22240`; that the pass's guard reads its byte from the voice's start, `[sp + 0xa00]`
  loaded at `0x247fc`, plus `0x499c` (`0x260e4`); and where the pass stores the timbre
  pair (`0x28174`, `0x2817c`).
- The table at `0x458650`: its 73 entries, their names, meter names and voice counts.
- The three output rows of the oscillator (`0x17a6e0`–`0x17a934`) and the pitch meter
  (`0x2835c`–`0x28494`).
- The publisher (`0x1ffc8`–`0x203e0`), `AaltoSynthView::setupWidgets` where it gives a
  dial its `signal_name_2`, `AaltoSynth::paramScopeVoices`, `Dial::setupParams`,
  `Dial::processPublishedSignal`, and the call of `Dial::drawScopeTrace` in `Dial::draw`
  (`0xe42f8`–`0xe4374`), with its condition: a message has come in, and the dial draws
  voices.

Measured the same day under the debugger, with the synthesizer's byte at `+ 0x1fc` set to
1 in a scratch render and the pairs read at the end of the oscillator stage, from `x19`:

- The pristine plugin: the pitch pair 220 … 220 with the index knob at zero, and 0.48 …
  0.48 with the knob at half and at full. The timbre pair 0.6 … 0.6 with its knob at 0.6,
  and 0.25 … 0.25 at 0.25.
- The build of the morning, with FM off, timbre on and the index knob at half: the timbre
  pair still 0.25 … 0.25.
- The build with the timbre-meter hook, FM off and timbre on, the pair of one block per
  eight hits:

  | Index knob | Timbre knob | Three blocks in a row |
  |---|---|---|
  | half | 0.25 | 0.0031 … 0.1141, 0.0975 … 0.4713, 0.2879 … 0.4969 |
  | full | 0.5 | 0.0062 … 0.2281, 0.1949 … 0.9425, 0.5759 … 0.9938 |
  | at 0.3, FM on too | 0.4 | 0.2519 … 0.3184, 0.3085 … 0.5328 |

  With timbre off, and with timbre on and the index knob at zero and nothing patched
  into it, the pair is the knob's position again, 0.5 … 0.5. The other meters read as in
  the pristine plugin.

- The sound with the hook and without it: a second dylib built from the same sources with
  the hook's expected word changed, so that it is refused, in a bundle of its own. 73
  renders through each, compared bit for bit: every combination of the three toggles at
  three index settings and two timbre knobs, each toggle switched in a held note both
  ways at three instants, 44.1 and 96 kHz, blocks of 32 and 128, two other notes. All 73
  are identical. The same for six renders with the editor byte set under the debugger,
  so that the store ran in each block.

Re-checked on 2026-12-10 for the popups' `locks` button and arrows, read-only, on the
thin slice:

- The word at `0x73324` and the one after it, straight from the file; that the listing
  has one reference to `0x73324`, the `bl` at `0x793a8`; and that the canary check and
  the epilogue of `makeWidgets` are all that follows it.
- The second pass of `buildSynthParameters`, instruction by instruction (correction 7);
  that `0x2cc77c` is the `strlen` stub, so that both constructors of a text `ml::Value`
  store `strlen` bytes and no terminator; and that `getTextValue()` makes a
  `TextFragment` of them.
- How `makeWidgets` makes the list, and that `0x2c00` is 88 paths. Of every instruction
  in the listing that addresses `+ 0xcd8`, `+ 0xce0`, `+ 0xce8`, `+ 0x5f0`, `+ 0x5f8` or
  `+ 0x600` of a register, the stores into the vector are `makeWidgets`' (`0x786f0`–
  `0x78714`) and, on the layer, the store to `+ 0x5f8` before its buffer is freed, in
  the constructor's cleanup (`0x50844`) and in the destructor (`0x83228`).
- `findAdjacentEligibleParam`, `sendMoveEligibility`, `handlePopupClose` and the
  popup's constructor, at the addresses "The move-list site" cites.

Read in the SDK's `editorhost` under the debugger, with breakpoints at `0x155078` (the
popup's parameter and the whole list), `0x157eb8` and `0x157f20` (each lookup of a
neighbour and its result), `0x1582f4` and `0x15870c` (`findTriggerWidget`), and at the
store that follows a lookup of `enabled` (`0x1b3d50`, then `ml::Value::operator=` at
`0x28847c`):

- Before the change, for the popup of `osc/am`: the processor has its description and
  `paramIsLockable` answers 1, the list has the 88 stock paths, all four lookups of a
  neighbour return nothing, the popup's sub-widgets get `enabled = 0`, the home buttons
  get 0, 0, 0, 1 in their order `lfo_button`, `locks_button`, `learn_button`,
  `number_button`, and both arrows 0. For `seq/loop` the same run: `seq/loop/lock` is
  found and its widget gets 1, the home buttons 0, 1, 0, 1, and the lookup for
  `lockable` finds `seq/trig`, so both arrows get 1.
- After it: the hook logs `88 -> 91 params`, and the list in memory reads
  `[66] osc/mod_out`, `[67] osc/am`, `[68] osc/timbre_mod`, `[69] osc/fm`,
  `[70] gate/level`.

Seen the same day in the `editorhost`, with the window captured at twice its size and
the darkest pixel of each item of a popup sampled:

| Item | `seq/loop` | `osc/am` | `osc/timbre_mod` | `osc/fm` |
|---|---|---|---|---|
| `back`, `LFO`, `learn` | 129, 155, 198 | 129, 155, 198 | 129, 155, 198 | 129, 155, 198 |
| `close`, `locks`, `num`, both arrows | 12, 38, 79 | 12, 38, 79 | 12, 38, 79 | 12, 38, 79 |

The first row is the greyed-out ink, the second the enabled one. And by clicking: the
`locks` page of `osc/am` shows `[ off ]`, then `[ on ]` after a click on it; → goes
`am`, `timbre`, `fm`, the gate's `level` dial, and ← comes back the same way, and from
`am` on to the oscillator's `mod_out` toggle; with the lock on, the `am` toggle is drawn
with the plugin's lock icon. With `am` on and locked, loading the stock preset "4 voice
long pluck" leaves it on and locked. With the lock off, loading "aalto piano lo" sets
`am` back to off, drawn as the `timbre` toggle is.

The same way, with the editor's window closed by its red button and breakpoints at the
layer's destructor: `~PopupsLayer` ran once, found 91 paths in a buffer of capacity 176,
which is the hook's, and freed that buffer's address (`0x8322c`); the host exited with
status 0.

Re-checked on 2026-12-11 for `ml::Vactrol`, read-only on the thin slice, and measured in
the harness through the mod's call table, which held `process` until 2026-12-13, on an
`aalto2mod::Vactrol` ("ml::Vactrol"):

- The eight symbols at `0x166d0c` to `0x166e80`; that in the whole binary no branch
  leads to `process` (`0x166e14`) or to `clear` (`0x166e0c`), one to `calcCoeffs`
  (`0x17648c`, besides the tail branch at `0x1764ac`) and two to `operator()`
  (`0x177f70`, `0x178160`).
- The constructor's three stores; `calcCoeffs`, `process` and `operator()`'s loop,
  instruction by instruction; the constants at `0x3fa6b0`, `0x3fa6b8` and `0x3fa6c0`,
  and `0x3e23d70a`, `0x3d4ccccd` and `0x40c90fdb`; that `0x2cc6f8` is the stub whose
  lazy pointer at `0x4a1820` binds `libSystem/_sinf`.
- In `AaltoSynth::setSampleRate`: the `fcvt s8, d0` and the `fmov s0, s8` before the
  call at `0x1e3d4`. In `AaltoOscillator::setSampleRate`: the `fdiv` at `0x1763a8`, the
  stores at `0x176484` and `0x176490`, and the two calls. In
  `AaltoOscillator::operator()`: the two copies into `sp + 0x1e60`, the arguments and
  the results of the two calls, the `fmax` chain from `0x1786c8` with `v0` zeroed at
  `0x178528`, and the reads of the second result from `0x17920c`.
- That `AaltoGate::setSampleRate` and `AaltoGate::operator()` are the callers of
  `ml::VactrolGR`.
- Measured in the harness at 44.1, 48 and 96 kHz: the oscillator's own `oneOverRate` and
  coefficients at `+0xe4` to `+0xf0`, and its second vactrol's (the coefficient table of
  the section).
- Measured at 48 kHz: the plugin's `calcCoeffs` and `process` on a vactrol tuned as the
  oscillator's own, single steps and both curves, in the vactrol's own units, 0 to 1
  and back.
- Measured at 48 kHz with the probe: `in7` call by call through the FM gate (the `in7`
  table of the section), its even pairs equal, 32 of 32, in the first call after each switch, and
  `in2`'s the same after a timbre knob step.
- That a float transcription of the two functions returns every coefficient and every
  value of those bit for bit, 427,348 steps of the fall included, and the `in7` table to
  six digits when it is stepped as the plugin steps its own (`mod/tests/dsp_tests.cpp`
  at the time; the tables the tests hold now are those of the section).
- The vendor's own index-knob path, with the gate open (`AALTO2MOD_PROBE_BUFFERS=row3,
  in7`): row 3 as `processVoice` hands it over, per host block for eight blocks after a
  knob step each way, and `in7` after it; and the same with `osc/fm` switched while a
  build with the gate disabled was in the harness, a build that was then replaced by the
  one tested, byte for byte.

One thing there is easy to misread. The oscillator is told the host's rate, and
`processCore` runs at twice it, so the vactrols seem to be stepped at twice the rate
they are tuned for. They are not: they run over the 64 host samples of the block, once
per voice block, and only what they output is held for two core samples. The `in7`
table is what tells: 32 steps to a core call, not 64.

Re-checked on 2026-12-13 for the vactrol on the oscillator's FM path, with REA on the
pristine arm64 slice, its SHA-256 `b8bfe203…9b04` once more and byte for byte the slice
of `build/pristine/Aalto 2.vst3`; measured in the harness through a copy of the tree
built with the diagnostic dump "ml::Vactrol" describes, and by calling the plugin's
functions by address in the pristine binary:

- The eight symbols of the class, instruction by instruction: the constructor's three
  stores at both of its addresses; `calcCoeffs`, with its constants, its three calls of
  `sinf` and the store of `{0.5, 2.0}` at `0x166df4`; `clear`; `process`, `0x166e14` to
  `0x166e7c`; and the block form, its zeroing of the result, its loop and its two
  stores of the value.
- Over the whole of `__text`, for each of the class's functions and for the
  oscillator's `setSampleRate`, `clear` and `operator()`: every branch to it, every
  `adrp`+`add` that makes its address, and every literal of it. The table in the
  section. Read again from the file the same day as this entry was written: the same.
- In the oscillator: the two constructions in its constructor; `setSampleRate`'s `fdiv`,
  its two stores and its two calls of `calcCoeffs`; that `clear` writes nothing from
  `+0xe0` on; in `operator()`, the two copies of the rows, the arguments and the results
  of the two calls of the block form, the clamp of the pitch increments, the splat at
  `0x178524`, the ceiling from there to `0x1787c4` and its constant at `0x1787a0`, the
  `fmax` chain on the block at `sp + 0x1960` and the `fmin` chain after it, the pairs
  read from `sp + 0x1b60` and stored into `in2`, the arguments `processCore` is given
  at `0x17a624`–`0x17a660`, and the `tbnz` that sends it back for the second call. In
  `processVoice`: the `fmov` of 20, and the clamp and the stores of row 3 into the
  input block. In `AaltoSynth::setSampleRate`: the `fcvt`, the four `fmov s0, s8` and
  the `clear` right after the oscillator's call.
- Not followed: how `in7` is made from the depth, from `0x178800` on, and which lanes
  of the two rows the ceiling pairs. Both are measured or left alone ("ml::Vactrol").
- Measured by address in the pristine binary, loaded whole: the block form against 64
  calls of `process`, 384 values over six rows, none differing, and the objects the
  same.
- Measured in the running plugin with the diagnostic, and replayed bit for bit: the
  plugin's `calcCoeffs` and block form, called by address in the pristine binary, on
  the recorded index rows as the routes read them — their mod depth, 0 … 1 — against
  what each route's vactrol and block held, in the six scenarios of the section's
  table: 33,550 records, none different, and the rates of every recorded vactrol the
  plugin's. The oscillator's own FM vactrol replayed the same way against its records
  differed in none either.
- Measured in the running plugin without the diagnostic: the AM route's release read
  from the rendered audio against the vactrol's own values; what is left of each route
  20 ms to 15 s after its switch-off, and when it stops reaching the output; the edges
  of the three toggles at 44.1, 48 and 96 kHz; and the timbre switch-on's level, with FM
  on and with FM off, for the README.
- The block form on a row of one value, called by address in the pristine binary, in
  the oscillator's units and in a route's: the tables of the section, and under 0.5 and
  under 0.1 at the same time at 44.1, 48 and 96 kHz.
- The suite after the change, from a clean build: `PASSED 116 FAILED 0` and `Ran 75
  tests … OK`. The build before it, `778c42d`, gave `PASSED 112 FAILED 0` and `Ran 72
  tests … OK` (the entry of 2026-12-12 below).

Re-checked on 2026-12-12 for the routes' depth, read-only on the thin slice, its SHA-256
`b8bfe203…9b04` again, and measured in the harness ("The patcher"):

- `AaltoSynth::processBlock` from `0x1e4f0` to `0x1e598`: the two checks and the sixteen
  copies of the matrix; the loop at `0x234e8` in `processVoice`; and the 45 entries of
  `kPatcherAmountParams`, with their strings.
- `AaltoSynthView::makeInputWidgets` around the construction of the `VoiceMeter`, and
  `VoiceMeter::processPublishedSignal`, instruction by instruction.
- The index row against the cord's amount, the first table of "The patcher", in the
  pristine plugin under the debugger; and that a cord from source 14 rises with
  envelope 1.
- The fault, before the change, in the setup that showed it: `timbre` on, FM off, both
  knobs at zero and envelope 2 patched into the mod index at full amount. The render was
  the one with `timbre` off, bit for bit (`max_abs_diff` 0). The pristine plugin's pitch
  dial moves in the same patch, its FM always on: its pair read 98.19 … 148.46 Hz at
  16 ms, 229.14 … 319.61 Hz at 19 ms and 0.48 … 2486.74 Hz at 267 ms.
- After the change, the same setup in the harness under the debugger, voice 0, the index
  row and the timbre pair:

  | Block | Time | Index row | Timbre pair |
  |---|---|---|---|
  | 1 | 1.33 ms | 0.00000 … 0.00000 | 0.00000 … 0.00000 |
  | 2 | 2.67 ms | 0.00065 … 0.01487 | 0.00000 … 0.00000 |
  | 10 | 13.33 ms | 3.97587 … 5.28164 | 0.00000 … 0.17827 |
  | 12 | 16.00 ms | 7.50789 … 9.45454 | 0.37494 … 0.52310 |
  | 14 | 18.67 ms | 12.68130 … 15.39228 | 0.11706 … 0.48409 |
  | 60 | 80.00 ms | 20.00000 … 20.00000 | 0.00000 … 0.98777 |
  | 200 | 266.67 ms | 20.00000 … 20.00000 | 0.00000 … 0.92533 |

  A pair of 0 … 0 in one block is no fault: `applyTimbreMod` holds the knob plus the
  modulator's swing between 0 and 1, so with the knob at zero a block in which the
  modulator stays below zero is 0 throughout. The dial draws the trace of its rings, not
  one block.
- `in7` against `in1` with the row standing at 20, with the probe.
- The suite, before and after the change: the two new harness tests,
  `AmRouteTests.test_am_route_follows_the_mod_index_as_patched` and
  `TimbreRouteTests.test_timbre_route_follows_the_mod_index_as_patched`, failed on the
  build before with `0.0 not greater than …: the route did not follow the envelope
  patched into the mod index`, and pass after, with the rest unchanged: `PASSED 112
  FAILED 0` and `Ran 72 tests … OK`. With the voice hook's copy of the row left out, and
  with the timbre hook reading the other half of it, the new unit tests fail.

## Hosting facts (Task 4, the offline harness)

Measured with `build/harness/aalto2_harness` against `build/pristine/Aalto 2.vst3`,
VST3 SDK 3.7.11 (local tree, `cmake/vst3sdk.local.cmake`).

- The plugin is a **united component**: `IEditController` queried on the component
  succeeds, `getControllerClassId` is not consulted, there is no `IConnectionPoint`,
  and a second `initialize` on the controller half answers `kResultFalse` (S_FALSE).
  The host must follow PlugProvider's order: try `queryInterface(IEditController)` on
  the component first, and never create a second factory instance. A second instance
  is a second `ClapAsVst3` wrapper with its own, empty process state.
- The plugin declares **0 audio input busses, 2 stereo output busses** (both `kMain`,
  default-active), and **1 input event bus** (default-active). It prints
  `AUDIO in: 0, out: 2` to stderr while initializing. `64-bit Audio Processing not
  supported` per the SDK validator, so `kSample32` only. All 47 validator tests pass.
- **The first process call is swallowed by the CLAP wrapper**, note events included:
  `ClapAsVst3::process` runs `Clap::ProcessAdapter::process`, which converts the
  events and sorts them, but `ml::CLAPPlugin::processAudio` does not run for that
  call; on the next call the adapter starts from an empty event list. The harness
  therefore renders one silent warm-up block before the note (and before any counted
  frame), exactly what a real host does between instantiation and the first note.
  Without it the render is a ~-84 dB shaped-noise bed with no response to notes or
  automation. With it the default render peaks at 0.2 (see below).
- With the warm-up, parameter automation through `IParameterChanges` reaches the
  DSP (verified: `--norm osc/pitch=0.9` changes the render far above the noise).

### Host parameters (from `aalto2_harness params`, 2647 parameters)

Groups: `MIDI` 2096 (learn entries), `seq` 211, `osc` 67, `delay` 55, `env2` 52,
`env1` 51, `out` 37, `filter` 29, `lfo` 21, `gate` 21, `input` 6, `master` 1.

Exact host titles (the `TITLE` substrings in `tools/harness_cli.py` are correct):

| Short name | Host title | ParamID | default normalized |
|---|---|---|---|
| pitch | `osc/pitch` | 1840404725 | 0.4285714 |
| ratio | `osc/ratio` | 1350412096 | 0.0625 |
| index | `osc/index` | 528761535 | 0 |
| timbre | `osc/timbre` | 620249328 | 0 |
| waveshape | `osc/waveshape` | 475520229 | 0.5 |
| noise | `osc/noise` | 847478453 | 0 |
| offset | `osc/offset` | 600624182 | 0.5 |

`osc/fm`, `osc/am` and `osc/timbre_mod` do not exist yet; the mod adds them (Tasks 6+).
Every short title above is also a prefix of siblings (`osc/pitch_exp_p`,
`osc/index/lfo/amount`, ...), which is why the harness resolves `--plain/--norm` keys
by exact title first, then by a substring that matches exactly one title.

Class from `aalto2_harness info`: `Audio Module Class` / `Aalto 2` /
`31DA39A2DC6352FF8E537D20DBE46618` / Madrona Labs / 2.0.3 (sdkVersion `VST 3.8.0`,
subCategories `Instrument|Synth`).

Default render facts (2.0 s, 48 kHz, block 64, note 69 at velocity 0.8):
`{"frames": 96000, "peak": 0.20041881501674652, "rms": 0.14463591712689206,
"first_nonzero": 64, "nonfinite": 0}`; two renders are bit-identical.
