#pragma once

#include <cstdint>

// Aalto 2 build 2.0.3, arm64 slice: every address, instruction word and structure offset
// the mod relies on. The research behind it is in docs/research/aalto-2.0.3-arm64.md.
//
// The slice is a non-PIE MH_BUNDLE with vmaddr 0, so every value is at once a virtual
// address and an offset into the thin slice, and every value fits in 32 bits.
//
// The whole table belongs to this one build: a vendor update moves everything in it.
// That is why a hook must find kWord… at kSite… before it changes anything.
namespace aalto2mod::b203 {

// ---- Build identity -------------------------------------------------------------------------

// The LC_UUID of the arm64 slice, the same in the pristine build and in the patched
// bundle (adding a load command does not change it). pluginImageBase() recognizes the
// loaded plugin by it: the bundle may be renamed or moved, and a pristine and a modded
// copy could be loaded in one process, where only the modded one depends on
// libaalto2mod.dylib.
inline constexpr unsigned char kArm64Uuid[16] = {
    0xe3, 0xbd, 0x93, 0x97, 0x3c, 0x95, 0x32, 0x6d, 0xb5, 0x81, 0x43, 0xe8, 0xdf, 0x26, 0xff, 0x70,
};

// ---- Code cave and file layout --------------------------------------------------------------

// 3712 zero bytes, the executable tail of __TEXT: one 16-byte veneer per hook goes here.
inline constexpr uint32_t kCaveAddr = 0x457180;
inline constexpr uint32_t kCaveEnd = 0x458000;

// The load commands end here; the zero-filled slack that follows runs up to __text.
inline constexpr uint32_t kLoadCommandsEnd = 0x1330;
inline constexpr uint32_t kFirstSectionAddr = 0x5f78;

// ---- Hook sites -----------------------------------------------------------------------------
// A hook replaces the word at kSite… with a branch to its stub. The stub executes the
// displaced instruction, which is that same word, and continues at kReturn….

// AaltoSynth::AaltoSynth(): buildSynthParameters() has just filled the description
// list at sp + 0xd8, and the loop that follows walks it from x19 to x20.
inline constexpr uint32_t kSiteParams = 0x8450; // ldp x19, x20, [sp, #0xd8]
inline constexpr uint32_t kWordParams = 0xa94dd3f3;
inline constexpr uint32_t kReturnParams = 0x8454;

// AaltoSynth::processVoice(): the `this` argument of the oscillator call. The stock
// code is this instruction, then two that put the 8-row input block (sp + 0x1d40)
// into x1, then the call at 0x27c20.
inline constexpr uint32_t kSiteVoice = 0x27c14; // add x0, x19, #0x160
inline constexpr uint32_t kWordVoice = 0x91058260;
// The one return point that is not four bytes past its site: the hook's own block for
// the oscillator goes into x1, so the stub resumes at the call itself and the stock
// instructions that set x1 (0x27c18, 0x27c1c) never run.
inline constexpr uint32_t kReturnVoice = 0x27c20;

// AaltoOscillator::processCore(): after the first loop, where the phases are stored
// back into the oscillator.
inline constexpr uint32_t kSiteCoreTimbre = 0x17674c; // stp w13, w12, [x21]
inline constexpr uint32_t kWordCoreTimbre = 0x290032ad;
inline constexpr uint32_t kReturnCoreTimbre = 0x176750;

// AaltoSynth::processVoice(): the oscillator stage is over and every meter of the
// modulation display is stored. The stock code is loading a table of constants for the
// gate stage, 0x28668 to 0x28670:
//     adrp x8, 0x2d2000 / add x8, x8, #0xca8 / ldp q0, q1, [x8, #0x40]
// x19 is the voice at + kVoiceX19Offset, as from the prologue on.
inline constexpr uint32_t kSiteTimbreMeter = 0x2866c; // add x8, x8, #0xca8
inline constexpr uint32_t kWordTimbreMeter = 0x9132a108;
inline constexpr uint32_t kReturnTimbreMeter = 0x28670;

// AaltoSynth::processBlock(): the publisher's one-voice meter pair, after it has computed
// the pair of the carrier's output level (index 68) into sp + 0x5c0 and before the
// editor-visible check that decides whether to publish it. The stock code is
//     ldrb w8, [x19, #0x1fc]
//     cmp w8, #1
//     b.ne 0x1ffbc
// x19 is the synthesizer, x27 the table entry's index, and the two floats of the pair
// sit at sp + 0x5c0 and sp + 0x5c4. No branch leads to 0x2017c or 0x20180: the site is
// reached after the pair is stored and falls through to the cmp.
inline constexpr uint32_t kSiteAmMeter = 0x2017c; // ldrb w8, [x19, #0x1fc]
inline constexpr uint32_t kWordAmMeter = 0x3947f268;
inline constexpr uint32_t kReturnAmMeter = 0x20180;

// AaltoOscillator::operator(): the instruction after the call to processCore.
inline constexpr uint32_t kSiteAfterCore = 0x17a66c; // mov w9, #0
inline constexpr uint32_t kWordAfterCore = 0x52800009;
inline constexpr uint32_t kReturnAfterCore = 0x17a670;

// The stack-protector load at the single normal exit of AaltoSynthView::makeOscWidgets
// (0x689a4–0x6bd94): every widget of the oscillator panel has been built and the
// temporaries of the function have been destroyed. x19 is the view and x20 points to
// the 24-byte ml::Rect of the section; makeOscWidgets sets both in its prologue
// (0x689e8, 0x689ec) and never reassigns them. No branch in the slice leads into
// 0x6b7dc–0x6b824: what follows the return point compares the canary, then restores
// the frame and returns (0x6b7e0–0x6b824).
inline constexpr uint32_t kSiteOscUi = 0x6b7dc; // ldur x8, [x29, #-0xa8]
inline constexpr uint32_t kWordOscUi = 0xf85583a8;
inline constexpr uint32_t kReturnOscUi = 0x6b7e0;

// The first instruction of AaltoSynthView::setupWidgets. makeWidgets has just stored
// the list of parameter paths that the popups' arrows step through (0x7870c–0x78714,
// kViewMoveListOffset) and calls setupWidgets as its last act (0x793a8), which is the
// only call of it in the slice: no branch leads to its entry either. x0 is the view,
// the function's only argument. See "The move-list site" in the research notes.
inline constexpr uint32_t kSiteMoveList = 0x73324; // stp d11, d10, [sp, #-0x80]!
inline constexpr uint32_t kWordMoveList = 0x6db82beb;
inline constexpr uint32_t kReturnMoveList = 0x73328;

// ---- Plugin functions, called by absolute address --------------------------------------------
// Never call these directly. They are reached through one table of function pointers,
// so that code built on them can be tested against a fake.

// ml::Path ml::runtimePath(const char*), result through x8.
inline constexpr uint32_t kFnRuntimePath = 0x2778cc;
// ml::Value::Value(const char*)
inline constexpr uint32_t kFnValueCtorCStr = 0x28890c;
// ml::Value::Value(float)
inline constexpr uint32_t kFnValueCtorFloat = 0x288694;
// ml::Value::Value(int)
inline constexpr uint32_t kFnValueCtorInt = 0x2886c8;
// ml::Value::Value(std::initializer_list<float>), x1 = data and w2 = count.
inline constexpr uint32_t kFnValueCtorFloatList = 0x2886e0;
// ml::Value::~Value()
inline constexpr uint32_t kFnValueDtor = 0x288658;
// bool ml::Value::operator==(const ml::Value&)
inline constexpr uint32_t kFnValueEq = 0x288bf4;
// ml::PropertyTree::PropertyTree(const std::initializer_list<ml::NamedValue>&)
inline constexpr uint32_t kFnPropertyTreeCtor = 0x1f365c;
// ml::PropertyTree::~PropertyTree(), complete object destructor (same address as
// Tree<Value>::~Tree): destroys the root Value and every child map node, but not the
// 88-byte object's storage. Only valid on a tree whose constructor succeeded.
inline constexpr uint32_t kFnPropertyTreeDtor = 0x1add4c;
// const ml::Value& ml::Tree<ml::Value>::operator[](ml::Path) const
inline constexpr uint32_t kFnTreeValueAt = 0x1b4220;
// float ml::ParameterStore::getRealFloatValueAtPath(ml::Path) const
inline constexpr uint32_t kFnRealFloatValueAtPath = 0xc227c;
// ml::Collection<ml::Widget>::add_unique<ToggleButton, std::initializer_list<ml::NamedValue>>
// (ml::Path, std::initializer_list<ml::NamedValue>): x0 collection, x1 ml::Path*,
// x2 data and w3 count.
inline constexpr uint32_t kFnAddUniqueToggle = 0x5d57c;
// AaltoSynthView::addControlLabel(const char* text, float size, ml::Vec2 pos,
// const char* color): x0 view, x1 text, s0 size, x2 Vec2* and x3 color.
inline constexpr uint32_t kFnAddControlLabel = 0x59418;
// operator new(unsigned long): its entry in __stubs, not the function itself.
inline constexpr uint32_t kFnOperatorNew = 0x2cc194;
// void ml::Vactrol::calcCoeffs(): from rateScale and oneOverRate, through three sinf
// calls, the rate of the rise, of the release and of the release in the dark, and the
// level the release begins to slow at, with its steepness. Touches nothing else of the
// object. Its one caller is AaltoOscillator::setSampleRate, twice.
inline constexpr uint32_t kFnVactrolCalcCoeffs = 0x166d3c;
// ml::SignalBlock ml::Vactrol::operator()(const ml::SignalBlockArrayBase<float>&): x0 the
// object, x1 the 64 input samples, and the block of the 64 stepped values through the
// hidden x8, which its paired 16-byte stores (0x166e88–0x166ea4) need 16 bytes aligned.
// The loop (0x166ec4–0x166f20) is one step, instruction for instruction the step of
// process(float) at 0x166e14 — the same three fused multiply-adds, so the same rounding —
// taken 64 times over, each result stored into the object (0x166f10) and into the block
// (0x166f14).
//
// It is the only way the plugin's oscillator steps a vactrol. AaltoOscillator::operator()
// calls it twice per voice block, at 0x177f70 on its row 4 and at 0x178160 on its row 3,
// and over the whole __text nothing else branches to it or takes its address. The same
// scan finds nothing that branches to process(float) or takes its address: the plugin
// never steps a vactrol one sample at a time, and neither does the mod. A route steps
// its vactrol as the oscillator does, through the block form (dsp.hpp, stepRouteVactrol).
inline constexpr uint32_t kFnVactrolProcessBlock = 0x166e80;

// ---- ml:: object layouts --------------------------------------------------------------------

inline constexpr uint32_t kValueSize = 64; // sizeof(ml::Value)
// ml::Value holds localData[48] first, then these three members.
inline constexpr uint32_t kValueLocalDataSize = 48;
inline constexpr uint32_t kValueDataPtrOffset = 48;     // dataPtr
inline constexpr uint32_t kValueTypeOffset = 56;        // type
inline constexpr uint32_t kValueSizeInBytesOffset = 60; // sizeInBytes

inline constexpr uint32_t kPathSize = 128; // sizeof(ml::Path)
// ml::Path holds elements[15], the FNV-1a hash of each segment, then these two.
inline constexpr uint32_t kPathElementCount = 15;
inline constexpr uint32_t kPathSizeOffset = 120; // size
inline constexpr uint32_t kPathCopyOffset = 121; // copy

inline constexpr uint32_t kNamedValueSize = 192;  // a Path name, then a Value value
inline constexpr uint32_t kPropertyTreeSize = 88; // one Tree<ml::Value>

// The ml::Vactrol, 32 bytes in eight floats. Two sit in AaltoOscillator, at +0xe0 and
// +0x100, and its operator() runs each through the block form once per voice block, over
// the 64 host samples of one of its input rows as the row stands:
// - the one at +0xe0, on row 3, the index (0x178160). What it steps is the FM depth in the
//   knob's own units: clamped below at 0 and above at the smaller of 11 and a limit that
//   depends on the pitch (0x178524–0x1787f8), it reaches processCore as in7 — measured,
//   with the probe: 11 times the pitch increment with the row at 20, held for two core
//   samples (the rest of operator(), from 0x178800, is not traced);
// - the one at +0x100, on row 4, the timbre (0x177f70), read in pairs into processCore's
//   in2 and nothing else, no clamp (0x179200–0x179444).
// The AM and the timbre route run their vactrols the same way — tuned as these are,
// stepped through the block form once per voice block, over the same index row — each
// reading the row as its mod depth, 0…1, where the oscillator's is fed the row as it
// stands (dsp.hpp, stepRouteVactrol). The layout is mirrored by aalto2mod::Vactrol in
// dsp.hpp; osc_state.hpp asserts it.
inline constexpr uint32_t kVactrolSize = 32;
// The oneOverRate of the oscillator's first vactrol: AaltoOscillator::setSampleRate
// stores 1 over the sample rate it was given there, then calls calcCoeffs
// (`str s10, [x19, #0xe4]` at 0x176484). The second's is stored the same way at +0x104
// (0x176490). The rate is the host's: AaltoSynth::setSampleRate hands the oscillator the
// same float it hands the LFO, the envelopes and the gate (`fmov s0, s8` at 0x1e3d0).
// Measured in the offline harness, read from the oscillator itself: 1/44100, 1/48000 and
// 1/96000 at those host rates, and coefUp 0.113734052, 0.104528464 and 0.0523359589.
// A route's vactrol is tuned for the rate it is stepped at, the host's, so it is given
// this store as it is (osc_state.hpp, tuneVactrols).
inline constexpr uint32_t kOscVactrolOneOverRate = 0xe4;

// A Tree is its own root node: a std::map, then the value.
inline constexpr uint32_t kTreeMapSize = 24;

// ml::Rect is 24 bytes: a vptr, then x, y, w and h. The constructor stores the four
// floats with one stp at +8 (0x1d99f0); makeOscWidgets reads them back with
// `ldur q0, [x20, #8]` (0x6aaf8) and `ldr s0, [x20, #0x14]` (0x6ab5c). A section
// rectangle is in grid cells.
inline constexpr uint32_t kRectSize = 24;
inline constexpr uint32_t kRectXOffset = 8;
inline constexpr uint32_t kRectYOffset = 0xc;
inline constexpr uint32_t kRectWOffset = 0x10;
inline constexpr uint32_t kRectHOffset = 0x14;

// ml::Vec2 is 24 bytes and polymorphic too: the vptr at +0, then x and y at +8 and
// +0xc. addControlLabel reads that pair with one ldr d (0x59560) and nothing else of
// the object it is handed.
inline constexpr uint32_t kVec2Size = 24;
inline constexpr uint32_t kVec2XOffset = 8;
inline constexpr uint32_t kVec2YOffset = 0xc;
// The vptr a ml::Vec2 carries: the vtable __ZTVN2ml4Vec2E (0x486e48) two header words
// in, at its first virtual function, the destructor (0x1ad738). makeInputWidgets
// builds it at 0x5bb04 and 0x5be14 and stores it at 0x5be18; makeOscWidgets does the
// same at 0x69f70, 0x6ab0c and 0x6ab10.
inline constexpr uint32_t kVec2Vptr = 0x486e58;

// ---- Collection<ml::Widget>: its tree and nodes ----------------------------------------------

// A collection is one word, the Tree* — null until something is added to it, which
// add_unique checks before doing anything (0x58a8c, 0x58a90).

// A Tree is 32 bytes: the first node in key order at +0, the end node at +8, the node
// count at +0x10 and the value at +0x18. The end node is the second word itself: its
// address is tree + 8, the root's parent, and its own word is the root. The count goes
// up by one with every insert (0x81bb0).
inline constexpr uint32_t kTreeBytes = 0x20;
inline constexpr uint32_t kTreeBeginOffset = 0;
inline constexpr uint32_t kTreeEndNodeOffset = 8;
inline constexpr uint32_t kTreeSizeOffset = 0x10;
inline constexpr uint32_t kTreeValueOffset = 0x18;

// A node is 72 bytes (operator new(0x48), 0x81c14): its std::map links — left, right,
// parent — and colour byte at +0x18 (__tree_balance_after_insert, 0x33a44), then the key
// at +0x20 and, at +0x28, the Tree of the rest of the widget's name, whose value is the
// widget's unique_ptr. The plugin's own loops read the widget at node + 0x40 (0x5011c).
inline constexpr uint32_t kNodeBytes = 0x48;
inline constexpr uint32_t kNodeLeftOffset = 0;
inline constexpr uint32_t kNodeRightOffset = 8;
inline constexpr uint32_t kNodeParentOffset = 0x10;
inline constexpr uint32_t kNodeKeyOffset = 0x20;
inline constexpr uint32_t kNodeChildTreeOffset = 0x28; // a Tree, so its value is at +0x40
inline constexpr uint32_t kNodeValueOffset = 0x40;

// ---- AaltoSynth and its voices --------------------------------------------------------------

inline constexpr uint32_t kSynthParamStore = 0x28; // AaltoSynth -> its ParameterStore
// AaltoSynth -> the real-value tree (ParameterStore + 0xd0).
inline constexpr uint32_t kSynthRealTreeOffset = 0xf8;
inline constexpr uint32_t kVoiceCount = 8;                // voice k is at synth + k * stride
inline constexpr uint32_t kVoiceStride = 0x4660;          // voice k is at synth + k * kVoiceStride
inline constexpr uint32_t kVoiceOscillatorOffset = 0x4b0; // Voice -> its oscillator

// ---- AaltoOscillator::processCore -----------------------------------------------------------
// x0 = this, x1…x7 = in1…in7. The other three arguments are on the stack behind the
// frame pointer fp, which is sp at entry minus 0x10.

inline constexpr uint32_t kCoreStackIn8 = 0x10; // [fp + 0x10]
inline constexpr uint32_t kCoreStackIn9 = 0x18; // [fp + 0x18]
inline constexpr uint32_t kCoreStackOut = 0x20; // [fp + 0x20]: keeps the modulator

// ---- AaltoOscillator::operator(), at the after-core hook -------------------------------------
// Where the half-block buffers lie relative to sp.

inline constexpr uint32_t kOscFrameCarrier = 0x1560; // x8: receives the carrier
inline constexpr uint32_t kOscFrameIn1 = 0x1460;
inline constexpr uint32_t kOscFrameIn2 = 0x1260;
inline constexpr uint32_t kOscFrameIn3 = 0x1160;
inline constexpr uint32_t kOscFrameIn4 = 0x1060;
inline constexpr uint32_t kOscFrameIn5 = 0xf60;
inline constexpr uint32_t kOscFrameIn6 = 0xd60;
inline constexpr uint32_t kOscFrameIn7 = 0xb60;
inline constexpr uint32_t kOscFrameIn8 = 0x960;
inline constexpr uint32_t kOscFrameIn9 = 0x760;
// [sp + 0x4d0] holds the pointer to the buffer that keeps the modulator.
inline constexpr uint32_t kOscFrameOutPointer = 0x4d0;

// ---- AaltoSynth::processVoice ----------------------------------------------------------------

inline constexpr uint32_t kVoiceOscRows = 0x1d40;          // 8-row input: sp + 0x1d40 + 0x100 * k
inline constexpr uint32_t kVoiceRowStride = 0x100;         // one row: 64 floats
inline constexpr uint32_t kVoiceOscRowCount = 8;           // the rows of that input block
inline constexpr uint32_t kProcessVoiceOscFromX19 = 0x160; // the oscillator is x19 + 0x160

// The oscillator reads the block it is called with through one pointer, from x1, with
// 128-bit loads at multiples of 16 bytes, and only at the top of its call
// (0x177e58–0x17822c): it copies all eight rows into its own frame and writes nothing
// back. A block handed to it in place of the plugin's own has to be 16 bytes aligned.
inline constexpr uint32_t kOscInputAlign = 16;

// ---- The modulation meter of a voice ---------------------------------------------------------
//
// While the editor is open, AaltoSynth::processVoice stores the least and the greatest
// value of each modulated control signal in the voice: two rows of kVoiceMeterCount
// floats, one slot per entry of the plugin's table of modulatable parameters (0x458650).
// Both rows are addressed from x19, which the function keeps at the voice at +
// kVoiceX19Offset (0x2227c): x19 + kVoiceMeterLeastFromX19 + 4 * index and x19 +
// kVoiceMeterGreatestFromX19 + 4 * index. After its voices, processBlock sends the slots
// of the parameters the table marks for it to the editor (0x1ffc8–0x203e0), from the
// same base: synth + voiceIndex * 0x4660 + 0x350 (0x1f71c). Every dial draws its own
// pair.
//
// The meter pass stores the timbre pair through x19: `str d26, [x19, #0x4498]` at
// 0x28174, the index row's least beside the timbre row's, and `str s27, [x19, x9]` with
// x9 = 0x45c0 at 0x2817c. Timbre, osc/timbre, is entry 38 of the table.

inline constexpr uint32_t kVoiceX19Offset = 0x350; // x19 is the voice at this offset
inline constexpr uint32_t kVoiceMeterCount = 73;   // one slot per entry of the plugin's table
inline constexpr uint32_t kVoiceMeterLeastFromX19 = 0x4404;
inline constexpr uint32_t kVoiceMeterGreatestFromX19 = 0x4528;
inline constexpr uint32_t kMeterIndexTimbre = 38; // osc/timbre in the plugin's table
inline constexpr uint32_t kVoiceMeterTimbreLeastFromX19 =
    kVoiceMeterLeastFromX19 + 4 * kMeterIndexTimbre; // 0x449c
inline constexpr uint32_t kVoiceMeterTimbreGreatestFromX19 =
    kVoiceMeterGreatestFromX19 + 4 * kMeterIndexTimbre; // 0x45c0

// The amplitude dial of the carrier: osc/carrier_out is entry 68 of the same table, its
// meter osc/carrier_out/meter, and its dial draws 1 voice. For the entries whose dial
// draws one voice the publisher does not read the voice's meter rows above: it reads
// the first and last samples of the entry's 64-sample smoothed parameter signal, at
// synth + 0x49e40 + 0x100 * index, and publishes their least and greatest as the pair
// (0x20148-0x2017c). The carrier-out meter hook of the mod runs at 0x2017c, after that
// pair is in the frame, and replaces it with the range of the carrier amplitude as the
// AM route swings it.
inline constexpr uint32_t kMeterIndexCarrierOut = 68; // osc/carrier_out in the table
inline constexpr uint32_t kSynthParamSignalBase = 0x49e40; // + 0x100 * index: 64 floats
inline constexpr uint32_t kPublisherPairStackOffset = 0x5c0; // from sp: least, greatest

// The byte that says whether the pass ran in a call. Unlike the rows it is addressed
// from the voice's start, x19 − kVoiceX19Offset: the prologue copies the synthesizer's
// byte at + 0x1fc into the voice there (0x22244, `strb w8, [x20, x9]` with x9 = 0x499c
// at 0x22258), and the pass is skipped while its bit 0 is clear (`ldrb w8, [x20, x28]`
// with x28 = 0x499c at 0x27d14, 0x27d24).
inline constexpr uint32_t kVoiceEditorVisible = 0x499c; // from the voice's start

// ---- AaltoSynthView -------------------------------------------------------------------------

// *(view + kCollectionViewOffset) is the object that holds the widget collections:
// makeOscWidgets loads it at 0x68b44 and addControlLabel at 0x594f0.
inline constexpr uint32_t kCollectionViewOffset = 8;
// ... + kCollectionOffset is the Collection<ml::Widget> the controls with a parameter
// go to. The seven stock add_unique<ToggleButton, …> call sites all load it into x0:
// 0x5bfd0, 0x5e7fc, 0x5ea40, 0x5f32c, 0x65c58, 0x67c04 and 0x67e28.
inline constexpr uint32_t kCollectionOffset = 0x210;
// ... + kLabelCollectionOffset is the one addControlLabel adds its TextLabels to
// (0x59698) and makeOscWidgets its three SVG images (0x69c50).
inline constexpr uint32_t kLabelCollectionOffset = 0x218;
// A widget's PropertyTree, constructed at widget + 8 (0x58acc).
inline constexpr uint32_t kWidgetPropertyTreeOffset = 8;

// The popups' list of parameters. ml::PopupsLayer is a base of the view at this
// offset: the view's constructor builds it there (0x4f2c0).
inline constexpr uint32_t kViewPopupsLayerOffset = 0x6e8;
// The layer keeps a std::vector<ml::Path> at this offset of its own: the parameters a
// popup's arrows move it along. findAdjacentEligibleParam reads the vector's three
// pointers there on every lookup (0x157ef4–0x157f00), and the layer's destructor frees
// its buffer with operator delete (0x83220–0x8322c).
inline constexpr uint32_t kPopupsLayerMoveListOffset = 0x5f0;
// The same vector from the view, where makeWidgets stores the list it makes from
// kStockMoveListSize parameter names (0x786f0–0x78714). Nothing else in the slice
// writes it, so a list the move-list hook grew lives until the view is destroyed.
// The elements are ml::Path, kPathSize bytes each.
inline constexpr uint32_t kViewMoveListOffset =
    kViewPopupsLayerOffset + kPopupsLayerMoveListOffset; // 0xcd8
inline constexpr uint32_t kStockMoveListSize = 88;

// The three floats every stock toggle is made from (makeInputWidgets, 0x5bed0–0x5bf18):
// the width and the height of its bounds rectangle, and its `size`. All three are in
// grid cells. The first two are not the size of a grid cell: the call sites store them
// as the bounds' width and height unchanged (0x5bf0c, 0x5bf10), which measures as
// 0.46 and 0.424 for every stock toggle (docs/ui-geometry.md).
inline constexpr uint32_t kViewToggleBoundsW = 0x1020; // float
inline constexpr uint32_t kViewToggleBoundsH = 0x1024; // float
inline constexpr uint32_t kViewToggleSize = 0x1028;    // float: `size` of a stock toggle
// The size of a label made by addControlLabel, and what is added to its position
// (0x5955c, 0x59564): its bounds are {pos + offset - size / 2, size}.
inline constexpr uint32_t kViewLabelSize = 0xe98;   // two floats: width, height
inline constexpr uint32_t kViewLabelOffset = 0xeb0; // two floats: x, y

} // namespace aalto2mod::b203
