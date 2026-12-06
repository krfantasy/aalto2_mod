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
    0xe3, 0xbd, 0x93, 0x97, 0x3c, 0x95, 0x32, 0x6d,
    0xb5, 0x81, 0x43, 0xe8, 0xdf, 0x26, 0xff, 0x70,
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
inline constexpr uint32_t kSiteParams = 0x8450;  // ldp x19, x20, [sp, #0xd8]
inline constexpr uint32_t kWordParams = 0xa94dd3f3;
inline constexpr uint32_t kReturnParams = 0x8454;

// AaltoSynth::processVoice(): the `this` argument of the oscillator call at 0x27c20.
inline constexpr uint32_t kSiteVoice = 0x27c14;  // add x0, x19, #0x160
inline constexpr uint32_t kWordVoice = 0x91058260;
inline constexpr uint32_t kReturnVoice = 0x27c18;

// AaltoOscillator::processCore(): the head of the first loop, which loads the two
// phase accumulators and then reads in6, the modulator pitch increment.
inline constexpr uint32_t kSiteCoreFm = 0x17665c;  // ldp w13, w12, [x0]
inline constexpr uint32_t kWordCoreFm = 0x2940300d;
inline constexpr uint32_t kReturnCoreFm = 0x176660;

// AaltoOscillator::processCore(): after the first loop, where the phases are stored
// back into the oscillator.
inline constexpr uint32_t kSiteCoreTimbre = 0x17674c;  // stp w13, w12, [x21]
inline constexpr uint32_t kWordCoreTimbre = 0x290032ad;
inline constexpr uint32_t kReturnCoreTimbre = 0x176750;

// AaltoOscillator::operator(): the instruction after the call to processCore.
inline constexpr uint32_t kSiteAfterCore = 0x17a66c;  // mov w9, #0
inline constexpr uint32_t kWordAfterCore = 0x52800009;
inline constexpr uint32_t kReturnAfterCore = 0x17a670;

// The epilogue of ml::Collection<ml::Widget>::add_unique<SVGImage, …> (0x6bd94), which
// AaltoSynthView::makeOscWidgets() calls three times: 0x69c64, 0x69dc4 and 0x69f2c.
// x19 and x20 are that function's own values here, not the caller's. makeOscWidgets
// keeps its view in x19 and its lev in x20; both are saved at [sp + 0xb8] and
// [sp + 0xb0] until the instruction at kReturnOscUi restores them.
inline constexpr uint32_t kSiteOscUi = 0x6be58;  // ldp x29, x30, [sp, #0xc0]
inline constexpr uint32_t kWordOscUi = 0xa94c7bfd;
inline constexpr uint32_t kReturnOscUi = 0x6be5c;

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

// ---- ml:: object layouts --------------------------------------------------------------------

inline constexpr uint32_t kValueSize = 64;  // sizeof(ml::Value)
// ml::Value holds localData[48] first, then these three members.
inline constexpr uint32_t kValueLocalDataSize = 48;
inline constexpr uint32_t kValueDataPtrOffset = 48;  // dataPtr
inline constexpr uint32_t kValueTypeOffset = 56;  // type
inline constexpr uint32_t kValueSizeInBytesOffset = 60;  // sizeInBytes

inline constexpr uint32_t kPathSize = 128;  // sizeof(ml::Path)
// ml::Path holds elements[15], the FNV-1a hash of each segment, then these two.
inline constexpr uint32_t kPathElementCount = 15;
inline constexpr uint32_t kPathSizeOffset = 120;  // size
inline constexpr uint32_t kPathCopyOffset = 121;  // copy

inline constexpr uint32_t kNamedValueSize = 192;  // a Path name, then a Value value
inline constexpr uint32_t kPropertyTreeSize = 88;  // one Tree<ml::Value>

// A Tree is its own root node: a std::map, then the value.
inline constexpr uint32_t kTreeMapSize = 24;

// ---- AaltoSynth and its voices --------------------------------------------------------------

inline constexpr uint32_t kSynthParamStore = 0x28;  // AaltoSynth -> its ParameterStore
// AaltoSynth -> the real-value tree (ParameterStore + 0xd0).
inline constexpr uint32_t kSynthRealTreeOffset = 0xf8;
inline constexpr uint32_t kVoiceStride = 0x4660;  // voice k is at synth + k * kVoiceStride
inline constexpr uint32_t kVoiceOscillatorOffset = 0x4b0;  // Voice -> its oscillator

// ---- AaltoOscillator::processCore -----------------------------------------------------------
// x0 = this, x1…x7 = in1…in7. The other three arguments are on the stack behind the
// frame pointer fp, which is sp at entry minus 0x10.

inline constexpr uint32_t kCoreStackIn8 = 0x10;  // [fp + 0x10]
inline constexpr uint32_t kCoreStackIn9 = 0x18;  // [fp + 0x18]
inline constexpr uint32_t kCoreStackOut = 0x20;  // [fp + 0x20]: keeps the modulator

// ---- AaltoOscillator::operator(), at the after-core hook -------------------------------------
// Where the half-block buffers lie relative to sp.

inline constexpr uint32_t kOscFrameCarrier = 0x1560;  // x8: receives the carrier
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
// [sp + 0x38]: the oscillator. operator() keeps its `this` there (0x178f38) and
// loads it into x0 before each of its two processCore calls (0x17a660).
inline constexpr uint32_t kOscFrameThis = 0x38;

// ---- AaltoSynth::processVoice ----------------------------------------------------------------

inline constexpr uint32_t kVoiceOscRows = 0x1d40;  // 8-row input: sp + 0x1d40 + 0x100 * k
inline constexpr uint32_t kVoiceRowStride = 0x100;  // one row: 64 floats
inline constexpr uint32_t kProcessVoiceOscFromX19 = 0x160;  // the oscillator is x19 + 0x160

// ---- AaltoSynthView -------------------------------------------------------------------------

// *(view + kCollectionViewOffset) is the object that holds the widget collections.
inline constexpr uint32_t kCollectionViewOffset = 8;
// ... + kCollectionOffset is the Collection<ml::Widget> that stock toggles are added
// to. The panel's SVG images are collected separately, 8 bytes further on at + 0x218.
inline constexpr uint32_t kCollectionOffset = 0x210;
inline constexpr uint32_t kWidgetPropertyTreeOffset = 8;  // a widget -> its PropertyTree
inline constexpr uint32_t kViewCellW = 0x1020;  // float: width of one grid cell
inline constexpr uint32_t kViewCellH = 0x1024;  // float: height of one grid cell

}  // namespace aalto2mod::b203
