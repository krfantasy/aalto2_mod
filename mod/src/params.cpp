#include "params.hpp"

#include "aalto_build.hpp"
#include "log.hpp"

#include <cstddef>
#include <cstring>
#include <new>
#include <string>
#include <utility>

namespace aalto2mod {

// The three mod parameters and their stock-shaped defaults, in the order they are
// appended: FM on by default, the other two off, so the default render is the
// pristine render.
constexpr const char* kModParamNames[3] = {"osc/fm", "osc/am", "osc/timbre_mod"};
constexpr float kModParamDefaults[3] = {1.0f, 0.0f, 0.0f};

void makeDescription(
    const ml::Api& api, std::array<ml::NamedValue, kDescriptionValueCount>& values,
    const char* name, float realDefault
)
{
    // Zeroed first: an empty Path and an undefined Value under every entry. Each Value
    // is then constructed where it stays, so its dataPtr points at itself.
    values.fill(ml::NamedValue{});
    values[0].name = api.runtimePath("name");
    api.valueFromCString(&values[0].value, name);
    values[1].name = api.runtimePath("range");
    api.valueFromFloats(&values[1].value, {0.f, 1.f});
    values[2].name = api.runtimePath("real_default");
    api.valueFromFloat(&values[2].value, realDefault);
    values[3].name = api.runtimePath("automatable");
    api.valueFromInt(&values[3].value, 1);
}

void makeLockDescription(
    const ml::Api& api, std::array<ml::NamedValue, kLockDescriptionValueCount>& values,
    const char* name
)
{
    // Zeroed first: an empty Path and an undefined Value under every entry. Each Value
    // is then constructed where it stays, so its dataPtr points at itself.
    values.fill(ml::NamedValue{});
    values[0].name = api.runtimePath("name");
    api.valueFromCString(&values[0].value, name);
    values[1].name = api.runtimePath("real_default"); // off, until the user locks the parameter
    api.valueFromFloat(&values[1].value, 0.f);
    values[2].name = api.runtimePath("view_param");
    api.valueFromInt(&values[2].value, 1);
    values[3].name = api.runtimePath("units");
    api.valueFromCString(&values[3].value, "list");
    values[4].name = api.runtimePath("listitems");
    api.valueFromCString(&values[4].value, "off/on");
}

void appendDescription(RawVector& vector, void* tree)
{
    if (vector.end != vector.cap) {
        *vector.end = tree;
        vector.end += 1;
        return;
    }

    // libc++ growth: new capacity = max(2 * capacity, size + 1) elements. The element
    // count is tiny here, so the size_t overflow checks of the real vector are left
    // out. The buffers come from ::operator new and go back through ::operator delete,
    // as the plugin's own vector does: it frees its final buffer with operator delete.
    const size_t size = static_cast<size_t>(vector.end - vector.begin);
    size_t capacity = size * 2;
    if (capacity < size + 1) {
        capacity = size + 1;
    }
    void** fresh = static_cast<void**>(::operator new(capacity * sizeof(void*)));
    if (vector.begin != nullptr) {
        std::memcpy(fresh, vector.begin, size * sizeof(void*)); // pointers move bitwise
        ::operator delete(vector.begin);
    }
    fresh[size] = tree;
    vector.begin = fresh;
    vector.end = fresh + size + 1;
    vector.cap = fresh + capacity;
}

namespace {

// Builds one description's PropertyTree and appends it to `list`, rolling the step back
// if any of its allocation or construction steps throws:
//   - if api.operatorNew throws, no tree exists and the description Values are destroyed;
//   - if api.propertyTreeCtor throws, the constructor has unwound itself and no tree was
//     completed: only its raw storage is released through api.operatorDelete (never its
//     destructor), and the description Values are destroyed;
//   - if appendDescription throws while growing the vector, the description Values have
//     already been destroyed and the fully constructed tree is destroyed through
//     api.propertyTreeDtor (its root Value and child map nodes) and only then is its
//     storage released through api.operatorDelete, as the list does not own it yet.
// The exception then propagates to the caller. The trees appended by earlier calls stay
// in `list`: appendDescription allocates its fresh buffer before changing the vector.
template <size_t N, size_t... I>
void appendOneDescription(
    const ml::Api& api, RawVector& list, std::array<ml::NamedValue, N>& description,
    std::index_sequence<I...>
)
{
    // The initializer_list copies the entries bitwise into its backing array, and those
    // copies are raw bytes as far as this code is concerned: the compiler never destroys
    // them (ml::Value is a plain struct here), and the constructor only reads them. The
    // originals in `description` are destroyed through the object that holds them, whose
    // inline dataPtrs point at themselves — exactly what the stock code does with its
    // six temporaries after the tree is built.
    const std::initializer_list<ml::NamedValue> items{description[I]...};

    void* tree = nullptr;
    try {
        tree = api.operatorNew(b203::kPropertyTreeSize);
        api.propertyTreeCtor(tree, items);
    }
    catch (...) {
        // Either no storage was allocated, or the constructor threw and unwound itself:
        // there is no completed tree to destroy, only raw storage to release.
        if (tree != nullptr) {
            api.operatorDelete(tree);
        }
        for (ml::NamedValue& entry : description) {
            api.valueDtor(&entry.value);
        }
        throw;
    }

    // The plugin's constructor has copied the properties into the tree, so the
    // description Values are ours to destroy now.
    for (ml::NamedValue& entry : description) {
        api.valueDtor(&entry.value);
    }

    try {
        appendDescription(list, tree);
    }
    catch (...) {
        // The list is as it was: appendDescription only changes it once its fresh buffer
        // exists. The tree is complete and nobody owns it, so destroy it the way the
        // plugin's unique_ptr<PropertyTree> deleter does — destructor first, then release
        // of the object's storage.
        api.propertyTreeDtor(tree);
        api.operatorDelete(tree);
        throw;
    }
}

template <size_t N>
void appendOneDescription(
    const ml::Api& api, RawVector& list, std::array<ml::NamedValue, N>& description
)
{
    appendOneDescription(api, list, description, std::make_index_sequence<N>{});
}

} // namespace

void addModParamDescriptions(const ml::Api& api, RawVector* list)
{
    if (list == nullptr) {
        return;
    }
    for (size_t i = 0; i < 3; ++i) {
        std::array<ml::NamedValue, kDescriptionValueCount> description{};
        makeDescription(api, description, kModParamNames[i], kModParamDefaults[i]);
        appendOneDescription(api, *list, description);
    }

    // Their locks, as the second pass of buildSynthParameters makes one for every
    // parameter it finds lockable (0x1940c–0x19938): the parameter's own name, then
    // "/lock". That pass is over when the params hook runs, so the mod makes its own.
    // The stock pass makes the name from the path's text (toText, 0x197b4) as a
    // Value(TextFragment); the parameter descriptions make theirs as a Value(const
    // char*) (0xb7f4). For one text the two are the same Value: strlen bytes, counted
    // without a terminator.
    for (size_t i = 0; i < 3; ++i) {
        const std::string lockName = std::string(kModParamNames[i]) + "/lock";

        std::array<ml::NamedValue, kLockDescriptionValueCount> description{};
        makeLockDescription(api, description, lockName.c_str());
        appendOneDescription(api, *list, description);
    }
}

} // namespace aalto2mod

// The C entry the params stub calls, at global scope with C linkage. The plugin
// functions come through the api table; a failure to build a description or to grow
// the vector must not take the plugin down, so everything is caught and logged.
extern "C" void onCtorParams(aalto2mod::RawVector* list)
{
    try {
        if (list != nullptr) {
            aalto2mod::addModParamDescriptions(aalto2mod::ml::pluginApi(), list);
        }
    }
    catch (...) {
        aalto2mod::logLine("onCtorParams: failed to append the mod parameter descriptions");
    }
}
