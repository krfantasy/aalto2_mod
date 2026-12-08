#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "fake_api.hpp"
#include "ml_types.hpp"
#include "params.hpp"

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

namespace {

using aalto2mod::ml::NamedValue;
using aalto2mod::ml::Path;
using aalto2mod::ml::Value;

bool samePath(const Path& a, const Path& b)
{
    return a.size == b.size && a.copy == b.copy &&
           std::memcmp(a.elements, b.elements, sizeof a.elements) == 0;
}

float floatOf(const Value& v)
{
    float f = 0.f;
    std::memcpy(&f, v.localData, sizeof f);
    return f;
}

int intOf(const Value& v)
{
    int i = 0;
    std::memcpy(&i, v.localData, sizeof i);
    return i;
}

} // namespace

TEST(makeDescription_builds_a_parameter_like_the_stock_toggles)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    // Built into the storage given, which is where every value then stays.
    std::array<NamedValue, aalto2mod::kDescriptionValueCount> desc{};
    aalto2mod::makeDescription(api, desc, "osc/fm", 1.f);

    // The four entries, in the stock order of the seq/loop toggle parameter.
    CHECK(samePath(desc[0].name, aalto2mod::ml::makePath("name")));
    CHECK(samePath(desc[1].name, aalto2mod::ml::makePath("range")));
    CHECK(samePath(desc[2].name, aalto2mod::ml::makePath("real_default")));
    CHECK(samePath(desc[3].name, aalto2mod::ml::makePath("automatable")));

    CHECK_EQ(desc[0].value.type, aalto2mod::ml::kText);
    CHECK_EQ(desc[0].value.sizeInBytes, 7u);
    CHECK(std::strcmp(reinterpret_cast<const char*>(desc[0].value.localData), "osc/fm") == 0);

    CHECK_EQ(desc[1].value.type, aalto2mod::ml::kFloatArray);
    CHECK_EQ(desc[1].value.sizeInBytes, 8u);
    float range[2] = {0.f, 0.f};
    std::memcpy(range, desc[1].value.localData, sizeof range);
    CHECK_EQ(range[0], 0.f);
    CHECK_EQ(range[1], 1.f);

    CHECK_EQ(desc[2].value.type, aalto2mod::ml::kFloat);
    CHECK_EQ(desc[2].value.sizeInBytes, 4u);
    CHECK_EQ(floatOf(desc[2].value), 1.f);

    CHECK_EQ(desc[3].value.type, aalto2mod::ml::kInt);
    CHECK_EQ(desc[3].value.sizeInBytes, 4u);
    CHECK_EQ(intOf(desc[3].value), 1);

    // An inline Value's dataPtr is the Value itself, the one in this storage: nothing
    // here was copied out of the function that built it.
    for (const NamedValue& entry : desc) {
        CHECK_EQ(entry.value.dataPtr, static_cast<const void*>(&entry.value));
    }
}

TEST(appendDescription_grows_an_empty_vector)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    aalto2mod::RawVector vector{nullptr, nullptr, nullptr};
    void* const tree = api.operatorNew(88);

    aalto2mod::appendDescription(vector, tree);

    CHECK_EQ(vector.end - vector.begin, static_cast<ptrdiff_t>(1));
    CHECK_EQ(*vector.begin, tree);

    std::free(vector.begin);
    std::free(tree);
}

TEST(appendDescription_doubles_a_full_vector_and_keeps_what_was_in_it)
{
    // A vector that is full: one tree in a buffer from ::operator new, as the plugin's
    // vectors are. The second tree goes to a buffer of twice the capacity, and the old
    // buffer is released the way it was allocated.
    void** const buffer = static_cast<void**>(::operator new(sizeof(void*)));
    void* const kept = reinterpret_cast<void*>(uintptr_t{1}); // only the pointer moves
    buffer[0] = kept;
    aalto2mod::RawVector vector{buffer, buffer + 1, buffer + 1};

    void* const added = reinterpret_cast<void*>(uintptr_t{2});
    aalto2mod::appendDescription(vector, added);

    CHECK_EQ(vector.end - vector.begin, static_cast<ptrdiff_t>(2));
    CHECK_EQ(vector.cap - vector.begin, static_cast<ptrdiff_t>(2));
    CHECK_EQ(vector.begin[0], kept);
    CHECK_EQ(vector.begin[1], added);
    ::operator delete(vector.begin);
}
