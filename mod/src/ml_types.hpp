#pragma once

// The ml:: objects of the plugin, mirrored, and the one table of plugin calls. The
// mod never calls a plugin function directly: every call goes through pluginApi(),
// so everything built on it runs in the unit tests against the fake table in
// mod/tests/fake_api.hpp.
//
// The layouts were verified against build 2.0.3 and the public madronalib headers;
// their numbers live in aalto_build.hpp (namespace b203).

#include "aalto_build.hpp"
#include "dsp.hpp"
#include "hooks.hpp"

#include <cstddef>
#include <cstdint>
#include <initializer_list>

namespace aalto2mod::ml {

enum ValueType : uint32_t {
    kUndefined = 0,
    kFloat = 1,
    kText = 2,
    kBlob = 3,
    kFloatArray = 4,
    kInt = 5,
};

// 24 bytes, polymorphic: the vptr the plugin's ml::Vec2 objects carry, then x and y,
// then eight bytes addControlLabel does not read — the pair at +8 is all it loads of
// the object it is handed. The (float, float) constructor leaves those eight bytes
// zero, as makeInputWidgets does before its label calls (0x5be10, 0x5c028).
//
// Non-trivial (the copy constructor is declared here and defined as defaulted after
// the class), so calls pass it by reference in a register, exactly as the plugin's
// own call sites of addControlLabel do.
struct Vec2 {
    const void* vptr;
    float x, y;
    unsigned char tail[b203::kVec2Size - b203::kVec2YOffset - sizeof(float)];
    Vec2(float px, float py);
    Vec2(const Vec2&);
};

// 64 bytes: 48 bytes of inline storage, then the data pointer, the type tag and the
// payload size. A small value lives in localData and dataPtr points at the Value
// itself; a large one is a heap buffer that dataPtr owns.
struct Value {
    unsigned char localData[b203::kValueLocalDataSize];
    void* dataPtr;
    ValueType type;
    uint32_t sizeInBytes;
};

// 128 bytes: up to 15 FNV-1a-hashed segments, then the element count and the copy
// flag. Trivially copyable, but declaring Path by value in the function-pointer
// types is what makes clang move it through memory — a result arrives through the
// hidden x8 — exactly as the plugin passes and returns it.
struct Path {
    uint64_t elements[b203::kPathElementCount];
    uint8_t size;
    bool copy;
};

// 192 bytes: a Path name, then a Value value.
struct NamedValue {
    Path name;
    Value value;
};

static_assert(sizeof(Value) == b203::kValueSize);
static_assert(offsetof(Value, dataPtr) == b203::kValueDataPtrOffset);
static_assert(offsetof(Value, type) == b203::kValueTypeOffset);
static_assert(offsetof(Value, sizeInBytes) == b203::kValueSizeInBytesOffset);
static_assert(sizeof(Path) == b203::kPathSize);
static_assert(offsetof(Path, size) == b203::kPathSizeOffset);
static_assert(offsetof(Path, copy) == b203::kPathCopyOffset);
static_assert(sizeof(NamedValue) == b203::kNamedValueSize);
static_assert(sizeof(Vec2) == b203::kVec2Size);
static_assert(offsetof(Vec2, x) == b203::kVec2XOffset);
static_assert(offsetof(Vec2, y) == b203::kVec2YOffset);

// The vptr is a runtime address, so it is computed when the object is made: with the
// plugin loaded it is the plugin's vtable, without it the unslid constant.
inline Vec2::Vec2(float px, float py)
    : vptr(reinterpret_cast<const void*>(pluginImageBase() + b203::kVec2Vptr)), x(px), y(py), tail{}
{
}

inline Vec2::Vec2(const Vec2&) = default;

// The plugin calls, with the signatures of the address table. A Path result or
// argument is by value (memory at the call level), and a VactrolBlock result arrives
// through the hidden x8; initializer_list arguments are lowered by this toolchain as
// {data, count} — by value for valueFromFloats, through a pointer for
// propertyTreeCtor — the same two-word form the plugin's own call sites and callees use.
struct Api {
    Path (*runtimePath)(const char*);
    void (*valueFromCString)(Value*, const char*);
    void (*valueFromFloat)(Value*, float);
    void (*valueFromInt)(Value*, int);
    void (*valueFromFloats)(Value*, std::initializer_list<float>);
    void (*valueDtor)(Value*);
    void* (*operatorNew)(size_t);
    void (*propertyTreeCtor)(void* self, const std::initializer_list<NamedValue>&);
    float (*realFloatValueAtPath)(const void* store, Path);
    const Value* (*treeValueAt)(const void* tree, Path);
    bool (*valueEq)(const Value*, const Value*);
    void (*addUniqueToggle)(void* collection, Path, std::initializer_list<NamedValue>);
    void (*addControlLabel)(void* view, const char* text, float size, Vec2, const char* color);
    // The vactrol the plugin smooths its oscillator's mod signals with, run by the
    // plugin's own code on an aalto2mod::Vactrol (dsp.hpp): calcCoeffs tunes one for a
    // sample rate, and the block form steps it over the 64 samples of a row at once, as
    // the oscillator steps its own two, once per voice block.
    void (*vactrolCalcCoeffs)(void* self);
    VactrolBlock (*vactrolProcessBlock)(void* self, const float* x);
};

// The same 64-bit FNV-1a of each '/'-separated segment as ml::runtimePath, without
// reading the plugin: the constants in the plan ("osc" 0x19feb01921c2125c and so on)
// are plain FNV-1a over the segment bytes, no terminator.
inline constexpr uint64_t hashSegment(const char* begin, const char* end)
{
    uint64_t hash = 0xcbf29ce484222325; // the FNV-1a offset basis
    for (const char* p = begin; p != end; ++p) {
        hash ^= static_cast<unsigned char>(*p);
        hash *= 0x100000001b3; // the FNV-1a prime
    }
    return hash;
}

inline constexpr Path makePath(const char* text)
{
    Path path{};
    path.copy = false;
    const char* segment = text;
    for (const char* p = text;; ++p) {
        if (*p == '/' || *p == '\0') {
            path.elements[path.size++] = hashSegment(segment, p);
            if (*p == '\0') {
                break;
            }
            segment = p + 1;
        }
    }
    return path;
}

// The plugin calls, read once: every entry is pluginImageBase() plus its b203::kFn…
// constant. In a process without the plugin (the unit tests) the base is 0 and the
// entries are the unslid addresses themselves.
inline const Api& pluginApi()
{
    static const Api api = [] {
        Api table{};
        const uintptr_t base = pluginImageBase();
        table.runtimePath =
            reinterpret_cast<decltype(table.runtimePath)>(base + b203::kFnRuntimePath);
        table.valueFromCString =
            reinterpret_cast<decltype(table.valueFromCString)>(base + b203::kFnValueCtorCStr);
        table.valueFromFloat =
            reinterpret_cast<decltype(table.valueFromFloat)>(base + b203::kFnValueCtorFloat);
        table.valueFromInt =
            reinterpret_cast<decltype(table.valueFromInt)>(base + b203::kFnValueCtorInt);
        table.valueFromFloats =
            reinterpret_cast<decltype(table.valueFromFloats)>(base + b203::kFnValueCtorFloatList);
        table.valueDtor = reinterpret_cast<decltype(table.valueDtor)>(base + b203::kFnValueDtor);
        table.operatorNew =
            reinterpret_cast<decltype(table.operatorNew)>(base + b203::kFnOperatorNew);
        table.propertyTreeCtor =
            reinterpret_cast<decltype(table.propertyTreeCtor)>(base + b203::kFnPropertyTreeCtor);
        table.realFloatValueAtPath = reinterpret_cast<decltype(table.realFloatValueAtPath)>(
            base + b203::kFnRealFloatValueAtPath
        );
        table.treeValueAt =
            reinterpret_cast<decltype(table.treeValueAt)>(base + b203::kFnTreeValueAt);
        table.valueEq = reinterpret_cast<decltype(table.valueEq)>(base + b203::kFnValueEq);
        table.addUniqueToggle =
            reinterpret_cast<decltype(table.addUniqueToggle)>(base + b203::kFnAddUniqueToggle);
        table.addControlLabel =
            reinterpret_cast<decltype(table.addControlLabel)>(base + b203::kFnAddControlLabel);
        table.vactrolCalcCoeffs =
            reinterpret_cast<decltype(table.vactrolCalcCoeffs)>(base + b203::kFnVactrolCalcCoeffs);
        table.vactrolProcessBlock = reinterpret_cast<decltype(table.vactrolProcessBlock)>(
            base + b203::kFnVactrolProcessBlock
        );
        return table;
    }();
    return api;
}

} // namespace aalto2mod::ml
