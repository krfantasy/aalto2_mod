#include "params.hpp"

#include "aalto_build.hpp"
#include "log.hpp"

#include <cstddef>
#include <cstring>
#include <new>
#include <string>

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

void addModParamDescriptions(const ml::Api& api, RawVector* list)
{
    if (list == nullptr) {
        return;
    }
    for (size_t i = 0; i < 3; ++i) {
        // The properties live here until the plugin has copied them.
        std::array<ml::NamedValue, kDescriptionValueCount> description{};
        makeDescription(api, description, kModParamNames[i], kModParamDefaults[i]);

        // The initializer_list copies the entries bitwise into its backing array, and
        // those copies are raw bytes as far as this code is concerned: the compiler
        // never destroys them (ml::Value is a plain struct here), and the constructor
        // only reads them. The originals in `description` are destroyed through the
        // object that holds them, whose inline dataPtrs point at themselves — exactly
        // what the stock code does with its six temporaries after the tree is built.
        const std::initializer_list<ml::NamedValue> items{
            description[0], description[1], description[2], description[3]
        };

        void* const tree = api.operatorNew(b203::kPropertyTreeSize);
        api.propertyTreeCtor(tree, items);
        for (ml::NamedValue& entry : description) {
            api.valueDtor(&entry.value);
        }

        appendDescription(*list, tree);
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

        // Built and destroyed as the parameters' trees above are: from bitwise copies,
        // through the objects that hold the Values.
        const std::initializer_list<ml::NamedValue> items{
            description[0], description[1], description[2], description[3], description[4]
        };

        void* const tree = api.operatorNew(b203::kPropertyTreeSize);
        api.propertyTreeCtor(tree, items);
        for (ml::NamedValue& entry : description) {
            api.valueDtor(&entry.value);
        }

        appendDescription(*list, tree);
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
