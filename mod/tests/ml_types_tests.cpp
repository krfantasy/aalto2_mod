#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "aalto_build.hpp"
#include "hooks.hpp"
#include "ml_types.hpp"

#include <cstddef>
#include <cstdint>

TEST(ml_layouts_match_the_plugin) {
  using namespace aalto2mod::ml;
  CHECK_EQ(sizeof(Value), size_t{64});
  CHECK_EQ(sizeof(Path), size_t{128});
  CHECK_EQ(sizeof(NamedValue), size_t{192});
  CHECK_EQ(offsetof(Value, dataPtr), size_t{48});
  CHECK_EQ(offsetof(Value, type), size_t{56});
  CHECK_EQ(offsetof(Value, sizeInBytes), size_t{60});
  CHECK_EQ(offsetof(Path, size), size_t{120});
  CHECK_EQ(offsetof(Path, copy), size_t{121});
}

TEST(makePath_hashes_segments_like_the_plugin) {
  using namespace aalto2mod::ml;
  const Path oscFm = makePath("osc/fm");
  CHECK_EQ(oscFm.elements[0], uint64_t{0x19feb01921c2125cull});  // "osc"
  CHECK_EQ(oscFm.elements[1], uint64_t{0x08985707b541cfdcull});  // "fm"
  CHECK_EQ(oscFm.size, uint8_t{2});
  CHECK_EQ(oscFm.copy, false);
  // The other segment hashes the plan pinned against the plugin.
  CHECK_EQ(makePath("osc/am").elements[1], uint64_t{0x089c3707b5458253ull});
  CHECK_EQ(makePath("osc/timbre_mod").elements[1], uint64_t{0x70f2598c2d72dd1full});
}

TEST(pluginApi_points_at_the_address_table) {
  using namespace aalto2mod::ml;
  const Api& api = pluginApi();
  // The unit-test process has no plugin loaded, so pluginImageBase() is 0 and every
  // entry is the unslid address from the address table itself.
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.runtimePath), uintptr_t{aalto2mod::b203::kFnRuntimePath});
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.valueFromCString), uintptr_t{aalto2mod::b203::kFnValueCtorCStr});
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.valueFromFloat), uintptr_t{aalto2mod::b203::kFnValueCtorFloat});
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.valueFromInt), uintptr_t{aalto2mod::b203::kFnValueCtorInt});
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.valueFromFloats), uintptr_t{aalto2mod::b203::kFnValueCtorFloatList});
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.valueDtor), uintptr_t{aalto2mod::b203::kFnValueDtor});
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.operatorNew), uintptr_t{aalto2mod::b203::kFnOperatorNew});
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.propertyTreeCtor), uintptr_t{aalto2mod::b203::kFnPropertyTreeCtor});
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.realFloatValueAtPath), uintptr_t{aalto2mod::b203::kFnRealFloatValueAtPath});
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.treeValueAt), uintptr_t{aalto2mod::b203::kFnTreeValueAt});
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.valueEq), uintptr_t{aalto2mod::b203::kFnValueEq});
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.addUniqueToggle), uintptr_t{aalto2mod::b203::kFnAddUniqueToggle});
  CHECK_EQ(reinterpret_cast<uintptr_t>(api.addControlLabel), uintptr_t{aalto2mod::b203::kFnAddControlLabel});
}
