#include "params.hpp"

#include "aalto_build.hpp"
#include "log.hpp"

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <new>

namespace aalto2mod {

// The three mod parameters and their stock-shaped defaults, in the order they are
// appended: FM on by default, the other two off, so the default render is the
// pristine render.
constexpr const char* kModParamNames[3] = {"osc/fm", "osc/am", "osc/timbre_mod"};
constexpr float kModParamDefaults[3] = {1.0f, 0.0f, 0.0f};

std::array<ml::NamedValue, 4> makeDescription(const ml::Api& api, const char* name,
                                              float realDefault) {
  // Zeroed first: an empty Path and an undefined Value under every entry. With the
  // return-slot construction (NRVO) the values live exactly where the caller reads
  // and destroys them, keeping every inline dataPtr self-consistent.
  std::array<ml::NamedValue, 4> description{};
  description[0].name = api.runtimePath("name");
  api.valueFromCString(&description[0].value, name);
  description[1].name = api.runtimePath("range");
  api.valueFromFloats(&description[1].value, {0.f, 1.f});
  description[2].name = api.runtimePath("real_default");
  api.valueFromFloat(&description[2].value, realDefault);
  description[3].name = api.runtimePath("automatable");
  api.valueFromInt(&description[3].value, 1);
  return description;
}

void appendDescription(RawVector& vector, void* tree) {
  if (vector.end != vector.cap) {
    *vector.end = tree;
    vector.end += 1;
    return;
  }

  // libc++ growth: new capacity = max(2 * capacity, size + 1) elements. The element
  // count is tiny here, so the size_t overflow checks of the real vector are left
  // out. The plugin's own vector code frees the final buffer with operator delete,
  // which pairs with ::operator new the way libc++ pairs them.
  const size_t size = static_cast<size_t>(vector.end - vector.begin);
  size_t capacity = size * 2;
  if (capacity < size + 1) {
    capacity = size + 1;
  }
  void** fresh = static_cast<void**>(::operator new(capacity * sizeof(void*)));
  if (vector.begin != nullptr) {
    std::memcpy(fresh, vector.begin, size * sizeof(void*));  // pointers move bitwise
    std::free(vector.begin);
  }
  fresh[size] = tree;
  vector.begin = fresh;
  vector.end = fresh + size + 1;
  vector.cap = fresh + capacity;
}

void addModParamDescriptions(const ml::Api& api, RawVector* list) {
  if (list == nullptr) {
    return;
  }
  for (size_t i = 0; i < 3; ++i) {
    std::array<ml::NamedValue, 4> description =
        makeDescription(api, kModParamNames[i], kModParamDefaults[i]);

    // The initializer_list copies the entries bitwise into its backing array, and
    // those copies are raw bytes as far as this code is concerned: the compiler
    // never destroys them (ml::Value is a plain struct here), and the constructor
    // only reads them. The originals in `description` are destroyed through the
    // object that holds them, whose inline dataPtrs point at themselves — exactly
    // what the stock code does with its six temporaries after the tree is built.
    const std::initializer_list<ml::NamedValue> items{
        description[0], description[1], description[2], description[3]};

    void* const tree = api.operatorNew(b203::kPropertyTreeSize);
    api.propertyTreeCtor(tree, items);
    for (ml::NamedValue& entry : description) {
      api.valueDtor(&entry.value);
    }

    appendDescription(*list, tree);
  }
}

}  // namespace aalto2mod

// The C entry the params stub calls, at global scope with C linkage. The plugin
// functions come through the api table; a failure to build a description or to grow
// the vector must not take the plugin down, so everything is caught and logged.
extern "C" void onCtorParams(aalto2mod::RawVector* list) {
  try {
    if (list != nullptr) {
      aalto2mod::addModParamDescriptions(aalto2mod::ml::pluginApi(), list);
    }
  } catch (...) {
    aalto2mod::logLine("onCtorParams: failed to append the mod parameter descriptions");
  }
}
