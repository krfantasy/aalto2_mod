#pragma once

// Plain implementations of the ml::Api entries a unit test needs: floats, ints and
// short texts are stored inline in localData, type and sizeInBytes are set, and
// runtimePath is makePath. An entry gets a fake implementation when a test first
// needs it; the entries left null here are realFloatValueAtPath, treeValueAt,
// valueEq, addUniqueToggle and addControlLabel. realFloatValueAtPath is faked in
// osc_state_tests.cpp, the one place it is read; addControlLabel is never faked:
// its callers are checked through makeToggleValues (Task 11).
//
// Like the plugin's inline values, the fakes point dataPtr at the Value itself. A
// bitwise copy of such a value keeps pointing at its original, which the plugin's
// destructor treats as an interior heap pointer — so values must be destroyed only
// through the object that holds them, the way params.cpp does.

#include "ml_types.hpp"

#include <cstdlib>
#include <cstring>

namespace aalto2mod::ml {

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

  return api;
}

}  // namespace aalto2mod::ml
