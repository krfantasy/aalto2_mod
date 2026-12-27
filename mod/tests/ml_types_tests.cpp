#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "aalto_build.hpp"
#include "hooks.hpp"
#include "ml_types.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <new>
#include <string>

TEST(ml_layouts_match_the_plugin)
{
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

TEST(makePath_hashes_segments_like_the_plugin)
{
    using namespace aalto2mod::ml;
    const Path oscFm = makePath("osc/fm");
    CHECK_EQ(oscFm.elements[0], uint64_t{0x19feb01921c2125cull}); // "osc"
    CHECK_EQ(oscFm.elements[1], uint64_t{0x08985707b541cfdcull}); // "fm"
    CHECK_EQ(oscFm.size, uint8_t{2});
    CHECK_EQ(oscFm.copy, false);
    // The other segment hashes the plan pinned against the plugin.
    CHECK_EQ(makePath("osc/am").elements[1], uint64_t{0x089c3707b5458253ull});
    CHECK_EQ(makePath("osc/timbre_mod").elements[1], uint64_t{0x70f2598c2d72dd1full});
}

TEST(makePath_treats_null_and_empty_texts_as_the_empty_path)
{
    using namespace aalto2mod::ml;
    // A null text and an empty text both stop before any segment: no elements, no size.
    const Path fromNull = makePath(nullptr);
    const Path fromEmpty = makePath("");
    for (const Path* path : {&fromNull, &fromEmpty}) {
        CHECK_EQ(path->size, uint8_t{0});
        CHECK_EQ(path->copy, false);
        for (uint64_t element : path->elements) {
            CHECK_EQ(element, uint64_t{0});
        }
    }
}

TEST(makePath_skips_leading_consecutive_and_trailing_slashes)
{
    using namespace aalto2mod::ml;
    // The same two segments as "osc/fm", with every empty segment around and between them
    // skipped: none is hashed and none counts towards size.
    const Path plain = makePath("osc/fm");
    const Path slashed = makePath("/osc//fm/");
    CHECK_EQ(slashed.size, uint8_t{2});
    CHECK_EQ(slashed.copy, false);
    CHECK_EQ(slashed.elements[0], uint64_t{0x19feb01921c2125cull}); // "osc"
    CHECK_EQ(slashed.elements[1], uint64_t{0x08985707b541cfdcull}); // "fm"
    CHECK_EQ(slashed.elements[2], uint64_t{0});
    CHECK(std::memcmp(slashed.elements, plain.elements, sizeof slashed.elements) == 0);

    // A text of slashes only leaves the empty path.
    const Path slashes = makePath("///");
    CHECK_EQ(makePath("/").size, uint8_t{0});
    CHECK_EQ(slashes.size, uint8_t{0});
    for (uint64_t element : slashes.elements) {
        CHECK_EQ(element, uint64_t{0});
    }

    // More slashes between and around the same two names still give "osc" and "fm".
    const Path more = makePath("//osc///fm//");
    CHECK_EQ(more.size, uint8_t{2});
    CHECK_EQ(more.elements[0], uint64_t{0x19feb01921c2125cull});
    CHECK_EQ(more.elements[1], uint64_t{0x08985707b541cfdcull});
}

TEST(makePath_stops_at_the_plugins_fifteen_elements)
{
    using namespace aalto2mod::ml;
    std::string fifteen;
    for (int i = 0; i < 15; ++i) {
        if (i != 0) {
            fifteen += '/';
        }
        fifteen += "s" + std::to_string(i);
    }
    const Path path15 = makePath(fifteen.c_str());
    CHECK_EQ(path15.size, uint8_t{15});
    CHECK_EQ(path15.copy, false);
    for (int i = 0; i < 15; ++i) {
        const std::string segment = "s" + std::to_string(i);
        CHECK_EQ(
            path15.elements[i],
            hashSegment(segment.data(), segment.data() + segment.size())
        );
    }

    // A sixteenth segment is ignored: the size stays 15 and the first fifteen elements are
    // exactly those of the fifteen-segment path. Nothing is written past elements[14],
    // and the sixteenth segment is not hashed into the last element.
    const Path path16 = makePath((fifteen + "/s15").c_str());
    CHECK_EQ(path16.size, uint8_t{15});
    CHECK_EQ(path16.copy, false);
    CHECK(std::memcmp(path16.elements, path15.elements, sizeof path16.elements) == 0);
    constexpr char kSixteenth[] = "s15";
    CHECK(path16.elements[14] != hashSegment(kSixteenth, kSixteenth + 3));

    // A trailing slash after the fifteenth segment adds no element.
    const Path trailing = makePath((fifteen + "/").c_str());
    CHECK_EQ(trailing.size, uint8_t{15});
    CHECK(std::memcmp(trailing.elements, path15.elements, sizeof trailing.elements) == 0);
}

TEST(Vec2_lays_out_vptr_x_y_like_the_plugin)
{
    using namespace aalto2mod::ml;
    // The plugin's ml::Vec2 is 24 bytes and polymorphic: the vptr at +0, x at +8, y at
    // +0xc, then eight bytes more.
    CHECK_EQ(sizeof(Vec2), size_t{24});
    CHECK_EQ(offsetof(Vec2, x), size_t{8});
    CHECK_EQ(offsetof(Vec2, y), size_t{12});
}

TEST(Vec2_carries_the_plugins_vptr_and_zeroes_its_last_eight_bytes)
{
    using namespace aalto2mod::ml;
    const Vec2 pos(1.5f, 6.36f);
    CHECK_EQ(sizeof(Vec2), size_t{24});
    if (sizeof(Vec2) != 24) {
        return; // nothing below can be read from a smaller object
    }

    // The object byte for byte, as a call hands it to addControlLabel.
    unsigned char bytes[24];
    std::memcpy(bytes, &pos, sizeof bytes);
    uint64_t vptr = 0;
    std::memcpy(&vptr, bytes, sizeof vptr);
    float x = 0.f;
    float y = 0.f;
    std::memcpy(&x, bytes + 8, sizeof x);
    std::memcpy(&y, bytes + 12, sizeof y);

    // __ZTVN2ml4Vec2E is at 0x486e48 and the vptr points past its two header words. No
    // plugin is loaded here, so the address is the unslid one.
    CHECK_EQ(vptr, uint64_t{0x486e58});
    CHECK_EQ(x, 1.5f);
    CHECK_EQ(y, 6.36f);
    // The last eight bytes are zero, as makeInputWidgets leaves them before a label call.
    uint64_t tail = 1;
    std::memcpy(&tail, bytes + 16, sizeof tail);
    CHECK_EQ(tail, uint64_t{0});

    // A copy is the same 24 bytes, the vptr included.
    const Vec2 copy(pos);
    unsigned char copied[24];
    std::memcpy(copied, &copy, sizeof copied);
    CHECK(std::memcmp(bytes, copied, sizeof bytes) == 0);
}

TEST(pluginApi_points_at_the_address_table)
{
    using namespace aalto2mod::ml;
    const Api& api = pluginApi();
    // The unit-test process has no plugin loaded, so pluginImageBase() is 0 and every
    // entry is the unslid address from the address table itself.
    CHECK_EQ(
        reinterpret_cast<uintptr_t>(api.runtimePath), uintptr_t{aalto2mod::b203::kFnRuntimePath}
    );
    CHECK_EQ(
        reinterpret_cast<uintptr_t>(api.valueFromCString),
        uintptr_t{aalto2mod::b203::kFnValueCtorCStr}
    );
    CHECK_EQ(
        reinterpret_cast<uintptr_t>(api.valueFromFloat),
        uintptr_t{aalto2mod::b203::kFnValueCtorFloat}
    );
    CHECK_EQ(
        reinterpret_cast<uintptr_t>(api.valueFromInt), uintptr_t{aalto2mod::b203::kFnValueCtorInt}
    );
    CHECK_EQ(
        reinterpret_cast<uintptr_t>(api.valueFromFloats),
        uintptr_t{aalto2mod::b203::kFnValueCtorFloatList}
    );
    CHECK_EQ(reinterpret_cast<uintptr_t>(api.valueDtor), uintptr_t{aalto2mod::b203::kFnValueDtor});
    CHECK_EQ(
        reinterpret_cast<uintptr_t>(api.operatorNew), uintptr_t{aalto2mod::b203::kFnOperatorNew}
    );
    // operatorDelete is the mod's own entry, not a plugin address: the plugin's operator
    // new is the process's global __Znwm, so the matching release is the process's global
    // operator delete. Releasing global-new memory through the entry is valid.
    CHECK(api.operatorDelete != nullptr);
    if (api.operatorDelete != nullptr) {
        api.operatorDelete(::operator new(16));
    }
    CHECK_EQ(
        reinterpret_cast<uintptr_t>(api.propertyTreeCtor),
        uintptr_t{aalto2mod::b203::kFnPropertyTreeCtor}
    );
    CHECK_EQ(
        reinterpret_cast<uintptr_t>(api.realFloatValueAtPath),
        uintptr_t{aalto2mod::b203::kFnRealFloatValueAtPath}
    );
    CHECK_EQ(
        reinterpret_cast<uintptr_t>(api.treeValueAt), uintptr_t{aalto2mod::b203::kFnTreeValueAt}
    );
    CHECK_EQ(reinterpret_cast<uintptr_t>(api.valueEq), uintptr_t{aalto2mod::b203::kFnValueEq});
    CHECK_EQ(
        reinterpret_cast<uintptr_t>(api.addUniqueToggle),
        uintptr_t{aalto2mod::b203::kFnAddUniqueToggle}
    );
    CHECK_EQ(
        reinterpret_cast<uintptr_t>(api.addControlLabel),
        uintptr_t{aalto2mod::b203::kFnAddControlLabel}
    );
}
