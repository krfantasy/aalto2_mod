#pragma once

// Plain implementations of the ml::Api entries a unit test needs: floats, ints and
// short texts are stored inline in localData as the plugin stores them (a text as
// strlen bytes with no terminator), type and sizeInBytes are set, and runtimePath is
// makePath. An entry gets a fake implementation when a test first needs it; the entries
// left null here are realFloatValueAtPath and valueEq. realFloatValueAtPath is faked in
// osc_state_tests.cpp, the one place it is read, and treeValueAt answers from the fake
// property trees below. addUniqueToggle, addControlLabel and propertyTreeCtor build
// nothing, propertyTreeDtor destroys nothing and valueDtor frees nothing: each only
// records what it was handed, in one of the lists in front of fakeApi. operatorNew
// allocates with malloc, and operatorDelete records the pointer it is given and frees
// it, so a test can see a tree destroyed and then released as two separate calls.
//
// Like the plugin's inline values, the fakes point dataPtr at the Value itself. A
// bitwise copy of such a value keeps pointing at its original, which the plugin's
// destructor treats as an interior heap pointer — so values must be destroyed only
// through the object that holds them, the way params.cpp does.

#include "dsp.hpp"
#include "ml_types.hpp"

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace aalto2mod::ml {

// ---- What a fake Value holds, copied out ----------------------------------------------------

// A Value as a fake found it, copied out at that moment: what it held stays readable
// after the caller has destroyed the Value itself.
struct ValueSnapshot {
    ValueType type = kUndefined;
    uint32_t sizeInBytes = 0;
    std::string text;          // a text: its bytes up to the terminator
    std::vector<float> floats; // a float, or the floats of a list
};

// Copies out what a Value holds. Like the plugin, it reads through dataPtr and never
// further than sizeInBytes says.
inline ValueSnapshot snapshot(const Value& value)
{
    ValueSnapshot out;
    out.type = value.type;
    out.sizeInBytes = value.sizeInBytes;
    if (value.dataPtr == nullptr) {
        return out;
    }
    const auto* bytes = static_cast<const unsigned char*>(value.dataPtr);
    if (value.type == kText) {
        size_t length = 0;
        while (length < value.sizeInBytes && bytes[length] != '\0') {
            ++length;
        }
        out.text.assign(reinterpret_cast<const char*>(bytes), length);
    }
    else if (value.type == kFloat || value.type == kFloatArray) {
        for (
            size_t offset = 0; offset + sizeof(float) <= value.sizeInBytes; offset += sizeof(float)
        ) {
            float element = 0.f;
            std::memcpy(&element, bytes + offset, sizeof element);
            out.floats.push_back(element);
        }
    }
    return out;
}

// ---- What the fake addUniqueToggle, addControlLabel and valueDtor were handed ------------------

// One property of a toggle as the fake addUniqueToggle found it. `holder` is the Value
// the caller built: the dataPtr of an inline Value at the moment of the call, which
// still names it after the initializer_list has copied the entry.
struct NamedValueSnapshot {
    Path name;
    ValueSnapshot value;
    const Value* holder = nullptr;
};

// One call of the fake addUniqueToggle.
struct ToggleCall {
    void* collection = nullptr;
    Path name;
    size_t count = 0;
    std::vector<NamedValueSnapshot> values;
};

// One call of the fake addControlLabel. The Vec2 is copied out field by field, the
// eight bytes addControlLabel does not read included.
struct LabelCall {
    void* view = nullptr;
    std::string text;
    float size = 0.f;
    const void* vptr = nullptr;
    float x = 0.f;
    float y = 0.f;
    uint64_t tail = 0;
    bool hasColor = false; // the path argument was not null
    std::string color;
};

// The calls of the fake addUniqueToggle, in order.
inline std::vector<ToggleCall>& fakeToggleCalls()
{
    static std::vector<ToggleCall> calls;
    return calls;
}

// The calls of the fake addControlLabel, in order.
inline std::vector<LabelCall>& fakeLabelCalls()
{
    static std::vector<LabelCall> calls;
    return calls;
}

// One call of the fake propertyTreeCtor: the tree it was to build, and the entries it
// was handed, each as the fake addUniqueToggle found them.
struct TreeCall {
    void* tree = nullptr;
    std::vector<NamedValueSnapshot> values;
};

// The calls of the fake propertyTreeCtor, in order.
inline std::vector<TreeCall>& fakeTreeCalls()
{
    static std::vector<TreeCall> calls;
    return calls;
}

// The Values the fake valueDtor was handed, in order.
inline std::vector<Value*>& fakeDestroyedValues()
{
    static std::vector<Value*> values;
    return values;
}

// The trees the fake propertyTreeDtor was handed, in order. The fake builds no tree
// nodes, so a destruction is only recorded; the storage is still released separately
// through operatorDelete.
inline std::vector<void*>& fakeDestroyedTrees()
{
    static std::vector<void*> trees;
    return trees;
}

// The pointers the fake operatorDelete was handed, in order. They are kept only as
// values to compare; the memory they name is already freed.
inline std::vector<void*>& fakeDeletedPointers()
{
    static std::vector<void*> pointers;
    return pointers;
}

// Forgets every recorded call. A test calls this before it reads the records.
inline void clearFakeCalls()
{
    fakeToggleCalls().clear();
    fakeLabelCalls().clear();
    fakeTreeCalls().clear();
    fakeDestroyedValues().clear();
    fakeDestroyedTrees().clear();
    fakeDeletedPointers().clear();
}

// ---- The fake property trees behind treeValueAt ---------------------------------------------
// A test registers a widget's properties under the address of its PropertyTree, which
// is what the code under test hands to treeValueAt.

// The registered values: the tree and the hash of the property's name — the one
// segment of every path the mod reads — to the Value.
inline std::map<std::pair<const void*, uint64_t>, Value>& fakePropertyStore()
{
    static std::map<std::pair<const void*, uint64_t>, Value> store;
    return store;
}

// Forgets every registered property. A test calls this before it registers any:
// widgets are built on the stack, so a later test's widget can land on an earlier
// test's address.
inline void clearFakeProperties()
{
    fakePropertyStore().clear();
}

// The Value of property `name` in the fake tree `tree`, undefined until a test builds
// it in place with one of the fake constructors above. Building in place is what keeps
// an inline dataPtr pointing at the Value that holds it.
inline Value& fakeProperty(const void* tree, const char* name)
{
    return fakePropertyStore()[std::make_pair(tree, makePath(name).elements[0])];
}

// ---- The fake ml::Vactrol ---------------------------------------------------------------------

// The plugin's two vactrol functions as its code reads in build 2.0.3: calcCoeffs at
// 0x166d3c and the block form at 0x166e80 (docs/research/aalto-2.0.3-arm64.md,
// "ml::Vactrol"). Float arithmetic in the order the instructions give it, fused where
// their fmadd and fmla fuse. The routes run the plugin's own functions in production;
// these are for the unit tests, which hold them to a double-precision reference of the
// same formulas and to values measured from the plugin itself (dsp_tests.cpp).

// 2pi as the plugin's literal, 0x40c90fdb. Each coefficient is a one-pole's for its
// cutoff: 800 Hz, 15.2 Hz and 0.152 Hz at rateScale 1.
constexpr float kFakeTwoPi = 6.2831855f;

inline void fakeVactrolCalcCoeffs(void* self)
{
    auto& v = *static_cast<Vactrol*>(self);
    v.coefUp = std::sinf(0.16f / std::fma(1e-4f, v.rateScale, 1e-4f) * kFakeTwoPi * v.oneOverRate);
    v.coefDown =
        std::sinf(0.16f / std::fma(0.01f, v.rateScale, 5e-4f) * kFakeTwoPi * v.oneOverRate);
    v.coefScale = std::sinf(v.oneOverRate * (0.16f / (v.rateScale + 0.05f) * kFakeTwoPi));
    v.level = 0.5f;
    v.two = 2.f;
}

// One step of the block form's loop (0x166ec4–0x166f20), which is the whole of
// process(float) at 0x166e14: the object's value moved one step toward `x`.
inline void fakeVactrolStep(Vactrol& v, float x)
{
    const float distance = x - v.y;
    const float dir = distance < 0.f ? -1.f : 1.f; // falling or rising
    // How dark the cell is: 0 while y is above level, 1 at y zero.
    float dark = (v.level - v.y) * v.two;
    if (dark > 1.f) {
        dark = 1.f;
    }
    if (dark < 0.f) {
        dark = 0.f;
    }
    const float fall = std::fma(v.coefDown, 1.f - dark, v.coefScale * dark);
    const float k = 0.5f * std::fma(1.f - dir, fall, v.coefUp * (dir + 1.f));
    v.y = std::fma(k, distance, v.y);
}

// The block form: kVactrolBlockSamples steps over as many input samples, each result
// into the object and into the block (0x166f10, 0x166f14).
inline VactrolBlock fakeVactrolProcessBlock(void* self, const float* x)
{
    auto& v = *static_cast<Vactrol*>(self);
    VactrolBlock out{};
    for (int i = 0; i < kVactrolBlockSamples; ++i) {
        fakeVactrolStep(v, x[i]);
        out.samples[i] = v.y;
    }
    return out;
}

// ---- The fake table ---------------------------------------------------------------------------

inline Api fakeApi()
{
    Api api{};

    api.runtimePath = [](const char* text) -> Path { return makePath(text); };

    api.valueFromCString = [](Value* v, const char* text) {
        // As ml::Value(const char*) stores it: strlen bytes, no terminator. A caller's
        // storage is zero-initialized, so the byte after the text stays '\0' where a test
        // reads it as a C string. Short texts only: localData holds 48 bytes.
        const size_t bytes = std::strlen(text);
        v->type = kText;
        v->sizeInBytes = static_cast<uint32_t>(bytes);
        std::memcpy(v->localData, text, bytes);
        v->dataPtr = v;
    };

    api.valueFromFloat = [](Value* v, float f) {
        v->type = kFloat;
        v->sizeInBytes = 4;
        std::memcpy(v->localData, &f, sizeof f);
        v->dataPtr = v;
    };

    api.valueFromInt = [](Value* v, int i) {
        v->type = kInt;
        v->sizeInBytes = 4;
        std::memcpy(v->localData, &i, sizeof i);
        v->dataPtr = v;
    };

    api.valueFromFloats = [](Value* v, std::initializer_list<float> list) {
        // Short arrays only: 12 floats fill localData.
        const size_t bytes = list.size() * sizeof(float);
        v->type = kFloatArray;
        v->sizeInBytes = static_cast<uint32_t>(bytes);
        std::memcpy(v->localData, list.begin(), bytes);
        v->dataPtr = v;
    };

    // The fakes never allocate for a Value, so there is nothing to release. The calls are
    // kept, because a test checks that every Value built for the plugin is destroyed,
    // once and through the object that holds it.
    api.valueDtor = [](Value* v) { fakeDestroyedValues().push_back(v); };

    // A tree from operatorNew is malloc memory until the list owns it; operatorDelete
    // records the pointer and releases it the same way.
    api.operatorNew = [](size_t bytes) -> void* { return std::malloc(bytes); };
    api.operatorDelete = [](void* pointer) {
        fakeDeletedPointers().push_back(pointer);
        std::free(pointer);
    };

    // The tree is left as operatorNew gave it; only what it was to be built from is kept.
    api.propertyTreeCtor = [](void* tree, const std::initializer_list<NamedValue>& entries) {
        TreeCall call;
        call.tree = tree;
        for (const NamedValue& entry : entries) {
            call.values.push_back(
                {entry.name, snapshot(entry.value), static_cast<const Value*>(entry.value.dataPtr)}
            );
        }
        fakeTreeCalls().push_back(std::move(call));
    };

    // The tree is not modelled, so destroying it only records that the code under test
    // called the destructor on a constructed tree; operatorDelete frees the storage.
    api.propertyTreeDtor = [](void* tree) { fakeDestroyedTrees().push_back(tree); };

    // What the plugin answers for a path the tree lacks: one shared, default-constructed
    // Value, whose type is undefined.
    api.treeValueAt = [](const void* tree, Path path) -> const Value* {
        static const Value kUndefined{};
        if (path.size == 0) {
            return &kUndefined;
        }
        const auto found = fakePropertyStore().find({tree, path.elements[path.size - 1]});
        return found == fakePropertyStore().end() ? &kUndefined : &found->second;
    };

    // The plugin's widget is not modelled, only what it would have been built from.
    api.addUniqueToggle = [](void* collection, Path name,
                             std::initializer_list<NamedValue> entries) {
        ToggleCall call;
        call.collection = collection;
        call.name = name;
        call.count = entries.size();
        for (const NamedValue& entry : entries) {
            call.values.push_back(
                {entry.name, snapshot(entry.value), static_cast<const Value*>(entry.value.dataPtr)}
            );
        }
        fakeToggleCalls().push_back(std::move(call));
    };

    api.addControlLabel = [](void* view, const char* text, float size, Vec2 pos,
                             const char* color) {
        LabelCall call;
        call.view = view;
        call.text = text;
        call.size = size;
        call.vptr = pos.vptr;
        call.x = pos.x;
        call.y = pos.y;
        std::memcpy(&call.tail, pos.tail, sizeof call.tail);
        call.hasColor = color != nullptr;
        if (color != nullptr) {
            call.color = color;
        }
        fakeLabelCalls().push_back(std::move(call));
    };

    api.vactrolCalcCoeffs = fakeVactrolCalcCoeffs;
    api.vactrolProcessBlock = fakeVactrolProcessBlock;

    return api;
}

} // namespace aalto2mod::ml
