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
#include <set>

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

// The text of the property `name` of a description the fake propertyTreeCtor was
// handed, or empty when the description has none.
std::string nameOf(const aalto2mod::ml::TreeCall& call)
{
    for (const aalto2mod::ml::NamedValueSnapshot& value : call.values) {
        if (samePath(value.name, aalto2mod::ml::makePath("name"))) {
            return value.value.text;
        }
    }
    return {};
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

TEST(makeLockDescription_builds_the_lock_of_a_parameter_like_the_stock_ones)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    std::array<NamedValue, aalto2mod::kLockDescriptionValueCount> desc{};
    aalto2mod::makeLockDescription(api, desc, "osc/am/lock");

    // The five entries, in the order of the pass that makes the stock locks.
    CHECK(samePath(desc[0].name, aalto2mod::ml::makePath("name")));
    CHECK(samePath(desc[1].name, aalto2mod::ml::makePath("real_default")));
    CHECK(samePath(desc[2].name, aalto2mod::ml::makePath("view_param")));
    CHECK(samePath(desc[3].name, aalto2mod::ml::makePath("units")));
    CHECK(samePath(desc[4].name, aalto2mod::ml::makePath("listitems")));

    // name: the lock's own path, as a text. The texts are compared by their bytes: the
    // plugin's Value stores strlen of them and no terminator, where the fake stores the
    // terminator too, and neither is what these checks are about.
    CHECK_EQ(desc[0].value.type, aalto2mod::ml::kText);
    CHECK(std::memcmp(desc[0].value.localData, "osc/am/lock", 11) == 0);

    // real_default: off. view_param: 1.
    CHECK_EQ(desc[1].value.type, aalto2mod::ml::kFloat);
    CHECK_EQ(desc[1].value.sizeInBytes, 4u);
    CHECK_EQ(floatOf(desc[1].value), 0.f);
    CHECK_EQ(desc[2].value.type, aalto2mod::ml::kInt);
    CHECK_EQ(desc[2].value.sizeInBytes, 4u);
    CHECK_EQ(intOf(desc[2].value), 1);

    // units: list. listitems: off/on.
    CHECK_EQ(desc[3].value.type, aalto2mod::ml::kText);
    CHECK(std::memcmp(desc[3].value.localData, "list", 4) == 0);
    CHECK_EQ(desc[4].value.type, aalto2mod::ml::kText);
    CHECK(std::memcmp(desc[4].value.localData, "off/on", 6) == 0);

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

TEST(addModParamDescriptions_appends_the_parameters_and_then_their_locks)
{
    using aalto2mod::ml::fakeDestroyedValues;
    using aalto2mod::ml::fakeTreeCalls;
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    aalto2mod::ml::clearFakeCalls();
    aalto2mod::RawVector list{nullptr, nullptr, nullptr};

    aalto2mod::addModParamDescriptions(api, &list);

    // Six descriptions: the three parameters, and after them the lock of each, as the
    // stock list has every lock after every parameter.
    const char* const names[] = {
        "osc/fm", "osc/am", "osc/timbre_mod", "osc/fm/lock", "osc/am/lock", "osc/timbre_mod/lock",
    };
    const ptrdiff_t count = list.end - list.begin;
    CHECK_EQ(count, static_cast<ptrdiff_t>(6));
    CHECK_EQ(fakeTreeCalls().size(), 6u);
    for (ptrdiff_t i = 0; i < count && i < 6; ++i) {
        // Each tree was built where the vector points, and is the description it should be.
        CHECK(i < static_cast<ptrdiff_t>(fakeTreeCalls().size()));
        if (i >= static_cast<ptrdiff_t>(fakeTreeCalls().size())) {
            break;
        }
        CHECK_EQ(fakeTreeCalls()[static_cast<size_t>(i)].tree, list.begin[i]);
        CHECK_EQ(nameOf(fakeTreeCalls()[static_cast<size_t>(i)]), std::string(names[i]));
    }

    // Every Value built for the plugin was destroyed through the object that holds it:
    // four per parameter, five per lock, so each one a tree was built from is among the
    // Values valueDtor was handed.
    CHECK_EQ(fakeDestroyedValues().size(), 3 * aalto2mod::kDescriptionValueCount +
                                              3 * aalto2mod::kLockDescriptionValueCount);
    const std::set<const Value*> destroyed(
        fakeDestroyedValues().begin(), fakeDestroyedValues().end()
    );
    for (const aalto2mod::ml::TreeCall& call : fakeTreeCalls()) {
        for (const aalto2mod::ml::NamedValueSnapshot& value : call.values) {
            CHECK(destroyed.count(value.holder) == 1);
        }
    }

    for (ptrdiff_t i = 0; i < count; ++i) {
        std::free(list.begin[i]);
    }
    std::free(list.begin);
}
