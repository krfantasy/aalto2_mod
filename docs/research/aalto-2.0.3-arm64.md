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
| osc-ui | `0x6b7dc` | `0xf85583a8` | `ldur x8, [x29, #-0xa8]` | `0x6b7e0` | `AaltoSynthView::makeOscWidgets(ml::Rect)` |

Every return point is four bytes past its site, but the voice hook's. The two stock
instructions after the voice site put the oscillator's input block into `x1`
(`0x27c18`, `0x27c1c`) and the call is `0x27c20`: the hook's C entry returns the block
the oscillator is to read, the stub moves it into `x1`, and the stub resumes at the call.
The osc-ui site is the stack-protector load at the single normal exit of
`makeOscWidgets`; see "The osc-ui site" below.

There are five hook sites. The site `0x17665c` in `AaltoOscillator::processCore`, first
taken for the FM gate, is not one: the gate is the voice hook's work, which has the
oscillator called with a copy of its input block in which the index row is zero
(`gatedInput` in `mod/src/osc_state.cpp`). (Corrected on 2026-12-08: this table listed
that site as a sixth hook. The same day the gate stopped zeroing the index row in the
plugin's own block, which it had done until then: "The modulation meter" below says
why.)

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

Arguments follow the Apple arm64 convention:

- `ml::Path ml::runtimePath(const char*)` returns its 128-byte result through the hidden
  pointer in `x8`.
- `ml::Value::Value(std::initializer_list<float>)` takes `x1` = data and `w2` = count.
- `add_unique<ToggleButton, …>` takes `x0` collection, `x1` `ml::Path*`, `x2` data and
  `w3` count.
- `AaltoSynthView::addControlLabel(const char* text, float size, ml::Vec2 pos,
  const char* color)` takes `x0` view, `x1` text, `s0` size, `x2` `Vec2*` and `x3` color.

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
- The call is skipped when `w24` is zero (`tbz w24, #0, 0x27d08` at `0x27c08`).
- After the call the 8-row input is read a second time, for the modulation meter; see
  "The modulation meter" below.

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

**Register liveness** at the hook return points, caller-saved registers only, read before
written:

- after-core, `0x17a670`: none besides the displaced `w9`.
- core-timbre, `0x176750`: `x1`, `x4`, `x8`, plus `w12` and `w13` before the displaced
  store. No vector register.
- voice, `0x27c20`: `x8`, and `x0` and `x1` are the call's arguments. `x30` is dead there:
  processVoice saved its return address in its prologue, and the `bl` at `0x27c20` sets
  it afresh.
- params, `0x8454`: none. The displaced load supplies `x19` and `x20`.
- osc-ui, `0x6b7e0`: `x8`, which the displaced load supplies. `x9` is written before it
  is read and the first branch follows its own `cmp`.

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
  in two builds: commit `2655738`, whose gate zeroed the row in the plugin's block, and
  the one with the copy. With FM on all 84 are equal. With FM off exactly two differ,
  the index row's: 0 in the first build and the knob's value in the second.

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
