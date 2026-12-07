#pragma once

// Plain implementations of the ml::Api entries a unit test needs: floats, ints and
// short texts are stored inline in localData, type and sizeInBytes are set, and
// runtimePath is makePath. An entry gets a fake implementation when a test first
// needs it; the entries left null here are realFloatValueAtPath, valueEq,
// addUniqueToggle and addControlLabel. realFloatValueAtPath is faked in
// osc_state_tests.cpp, the one place it is read; treeValueAt answers from the fake
// property trees below; addControlLabel is never faked: its callers are checked
// through makeToggleValues.
//
// Like the plugin's inline values, the fakes point dataPtr at the Value itself. A
// bitwise copy of such a value keeps pointing at its original, which the plugin's
// destructor treats as an interior heap pointer — so values must be destroyed only
// through the object that holds them, the way params.cpp does.

#include "ml_types.hpp"

#include <cstdlib>
#include <cstring>
#include <map>
#include <utility>

namespace aalto2mod::ml {

// ---- The fake property trees behind treeValueAt ---------------------------------------------
// A test registers a widget's properties under the address of its PropertyTree, which
// is what the code under test hands to treeValueAt.

// The registered values: the tree and the hash of the property's name — the one
// segment of every path the mod reads — to the Value.
inline std::map<std::pair<const void*, uint64_t>, Value>& fakePropertyStore() {
  static std::map<std::pair<const void*, uint64_t>, Value> store;
  return store;
}

// Forgets every registered property. A test calls this before it registers any:
// widgets are built on the stack, so a later test's widget can land on an earlier
// test's address.
inline void clearFakeProperties() {
  fakePropertyStore().clear();
}

// The Value of property `name` in the fake tree `tree`, undefined until a test builds
// it in place with one of the fake constructors above. Building in place is what keeps
// an inline dataPtr pointing at the Value that holds it.
inline Value& fakeProperty(const void* tree, const char* name) {
  return fakePropertyStore()[std::make_pair(tree, makePath(name).elements[0])];
}

inline Api fakeApi() {
  Api api{};

  api.runtimePath = [](const char* text) -> Path { return makePath(text); };

  api.valueFromCString = [](Value* v, const char* text) {
    const size_t bytes = std::strlen(text) + 1;  // short texts only: localData holds 48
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

  // The fakes never allocate, so there is nothing to release.
  api.valueDtor = [](Value*) {};

  api.operatorNew = [](size_t bytes) -> void* { return std::malloc(bytes); };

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

  return api;
}

}  // namespace aalto2mod::ml
