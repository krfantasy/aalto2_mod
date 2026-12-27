#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "fake_api.hpp"
#include "ml_types.hpp"
#include "params.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using aalto2mod::RawVector;
using aalto2mod::ml::Api;
using aalto2mod::ml::NamedValue;
using aalto2mod::ml::Path;
using aalto2mod::ml::Value;
using aalto2mod::ml::clearFakeCalls;
using aalto2mod::ml::fakeApi;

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

// ---- Throwing fakes for the exception-safety tests -------------------------------------------
//
// ml::Api holds plain function pointers, so the fakes that throw are plain functions with
// their state at file scope.

using PropertyTreeCtor = void (*)(void*, const std::initializer_list<NamedValue>&);

PropertyTreeCtor g_recordPropertyTreeCtor = nullptr;
int g_propertyTreeCtorCalls = 0;
int g_throwOnPropertyTreeCtorCall = -1;
void* g_failedTree = nullptr;
std::vector<const Value*> g_attemptedHolders;

// Forwards every call to the fake's own recorder except call number
// g_throwOnPropertyTreeCtorCall (zero-based), which remembers the raw tree and the
// description Values it was handed, then throws as a failing allocation inside the
// plugin's constructor would.
void throwingPropertyTreeCtor(void* tree, const std::initializer_list<NamedValue>& entries)
{
    const int call = g_propertyTreeCtorCalls++;
    if (call == g_throwOnPropertyTreeCtorCall) {
        g_failedTree = tree;
        g_attemptedHolders.clear();
        for (const NamedValue& entry : entries) {
            g_attemptedHolders.push_back(static_cast<const Value*>(entry.value.dataPtr));
        }
        throw std::runtime_error("propertyTreeCtor: allocation failed");
    }
    g_recordPropertyTreeCtor(tree, entries);
}

int g_operatorNewCalls = 0;
int g_throwOnOperatorNewCall = -1;

// The fake operator new of the throwing runs: forwards to malloc, except on call number
// g_throwOnOperatorNewCall (zero-based), where it throws std::bad_alloc before allocating.
void* throwingOperatorNew(size_t bytes)
{
    if (g_operatorNewCalls++ == g_throwOnOperatorNewCall) {
        throw std::bad_alloc();
    }
    return std::malloc(bytes);
}

// Runs addModParamDescriptions against a fake table whose propertyTreeCtor throws on
// call `throwOnCall` and whose operatorNew throws on call `throwOnNewCall` (both
// zero-based; -1 never throws). The fake records are cleared first; what the fakes
// recorded stays for the caller to check.
bool addDescriptionsWithFailure(RawVector& list, int throwOnCall, int throwOnNewCall = -1)
{
    const Api base = fakeApi();
    g_recordPropertyTreeCtor = base.propertyTreeCtor;

    Api api = base;
    if (throwOnCall >= 0) {
        api.propertyTreeCtor = &throwingPropertyTreeCtor;
    }
    g_propertyTreeCtorCalls = 0;
    g_throwOnPropertyTreeCtorCall = throwOnCall;
    g_failedTree = nullptr;
    g_attemptedHolders.clear();

    if (throwOnNewCall >= 0) {
        api.operatorNew = &throwingOperatorNew;
    }
    g_operatorNewCalls = 0;
    g_throwOnOperatorNewCall = throwOnNewCall;

    clearFakeCalls();
    bool threw = false;
    try {
        aalto2mod::addModParamDescriptions(api, &list);
    }
    catch (const std::exception&) {
        threw = true;
    }
    return threw;
}

// The Values the fake valueDtor should have been handed, in order: for every tree the
// fake constructor recorded, the Values it was handed; then, for a constructor that
// threw, the Values that constructor was handed (recorded by throwingPropertyTreeCtor).
std::vector<const Value*> expectedDestroyedValues()
{
    std::vector<const Value*> expected;
    for (const aalto2mod::ml::TreeCall& call : aalto2mod::ml::fakeTreeCalls()) {
        for (const aalto2mod::ml::NamedValueSnapshot& value : call.values) {
            expected.push_back(value.holder);
        }
    }
    expected.insert(expected.end(), g_attemptedHolders.begin(), g_attemptedHolders.end());
    return expected;
}

// Checks that the fake valueDtor was handed exactly `expected`, in that order. The same
// stack addresses can occur across loop iterations, so equality is by sequence, not set.
void checkDestroyedValuesInOrder(const std::vector<const Value*>& expected)
{
    const std::vector<Value*>& destroyed = aalto2mod::ml::fakeDestroyedValues();
    CHECK_EQ(destroyed.size(), expected.size());
    for (size_t i = 0; i < expected.size() && i < destroyed.size(); ++i) {
        CHECK_EQ(static_cast<const Value*>(destroyed[i]), expected[i]);
    }
}

// Frees what addModParamDescriptions appended: each tree came from the fake operatorNew
// (malloc), the buffer from appendDescription's ::operator new.
void releaseDescriptions(RawVector& list)
{
    for (void** entry = list.begin; entry != list.end; ++entry) {
        std::free(*entry);
    }
    ::operator delete(list.begin);
    list = {nullptr, nullptr, nullptr};
}

// ---- Fixed-array fakes for the append rollback test ------------------------------------------
//
// The append-rollback test records through fixed arrays and calls nothing that allocates,
// so that no allocation happens between arming the failure and appendDescription's growth
// of the list.
constexpr size_t kMaxRecordedValues = 8;
void* g_pendingTree = nullptr;
std::array<const Value*, kMaxRecordedValues> g_pendingHolders{};
size_t g_pendingHolderCount = 0;
std::array<const Value*, kMaxRecordedValues> g_destroyedHolders{};
size_t g_destroyedHolderCount = 0;

// Stands in for propertyTreeCtor: remembers the raw tree and the Values it was handed.
void recordingPropertyTreeCtor(void* tree, const std::initializer_list<NamedValue>& entries)
{
    g_pendingTree = tree;
    g_pendingHolderCount = 0;
    for (const NamedValue& entry : entries) {
        if (g_pendingHolderCount < g_pendingHolders.size()) {
            g_pendingHolders[g_pendingHolderCount++] =
                static_cast<const Value*>(entry.value.dataPtr);
        }
    }
}

// Stands in for valueDtor: remembers the Values destroyed, without allocating.
void recordingValueDtor(Value* value)
{
    if (g_destroyedHolderCount < g_destroyedHolders.size()) {
        g_destroyedHolders[g_destroyedHolderCount++] = value;
    }
}

// One step in the life of a constructed tree, recorded in order: its destructor or the
// release of its storage. The fixed array keeps the rollback test allocation-free.
enum class TreeEventKind {
    kDestroyed,
    kDeleted,
};

struct TreeEvent {
    TreeEventKind kind;
    void* tree;
};

constexpr size_t kMaxTreeEvents = 8;
std::array<TreeEvent, kMaxTreeEvents> g_treeEvents{};
size_t g_treeEventCount = 0;

void recordTreeEvent(TreeEventKind kind, void* tree)
{
    if (g_treeEventCount < g_treeEvents.size()) {
        g_treeEvents[g_treeEventCount++] = TreeEvent{kind, tree};
    }
}

// Stands in for propertyTreeDtor: remembers that the constructed tree was destroyed.
// The fake tree has no child nodes to free.
void recordingPropertyTreeDtor(void* tree)
{
    recordTreeEvent(TreeEventKind::kDestroyed, tree);
}

// Stands in for operatorDelete: remembers the release that must follow the destructor,
// then frees the storage the fake operatorNew allocated with malloc.
void recordingOperatorDelete(void* pointer)
{
    recordTreeEvent(TreeEventKind::kDeleted, pointer);
    std::free(pointer);
}

bool g_failAllocation = false;
size_t g_failAllocationBytes = 0;
int g_allocationFailures = 0;

// Arms one failure for the next `bytes`-byte allocation and disarms it when the test
// leaves, whether normally or by an exception.
class ArmedAllocationFailure {
public:
    explicit ArmedAllocationFailure(size_t bytes)
    {
        g_failAllocationBytes = bytes;
        g_failAllocation = true;
        g_allocationFailures = 0;
    }
    ~ArmedAllocationFailure() { g_failAllocation = false; }
    ArmedAllocationFailure(const ArmedAllocationFailure&) = delete;
    ArmedAllocationFailure& operator=(const ArmedAllocationFailure&) = delete;
};

} // namespace

// ---- The test executable's global operator new, for the append rollback test -----------------
//
// appendDescription grows the list with the process's global ::operator new, as the
// plugin's own std::vector does, so the fake api table cannot make that allocation fail.
// For the one test that needs it to fail, the test executable replaces the process's
// global operator new: unless armed it allocates with malloc exactly as the platform's
// default operator new does, and while armed the next allocation of the armed size throws
// std::bad_alloc before allocating. The switch is armed for one call only.
void* operator new(size_t bytes)
{
    if (g_failAllocation && bytes == g_failAllocationBytes) {
        g_failAllocation = false;
        ++g_allocationFailures;
        throw std::bad_alloc();
    }
    void* const pointer = std::malloc(bytes == 0 ? 1 : bytes);
    if (pointer == nullptr) {
        throw std::bad_alloc();
    }
    return pointer;
}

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
    // strlen("osc/fm") bytes, with no terminator: the whole array was zeroed above, so
    // the byte after the text is still '\0' and strcmp ends there as the plugin's would.
    CHECK_EQ(desc[0].value.sizeInBytes, 6u);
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

    // name: the lock's own path, as a text. As in the plugin, a text Value stores strlen
    // of its bytes and no terminator; the storage was zeroed first, so the byte after
    // each text is still '\0'.
    CHECK_EQ(desc[0].value.type, aalto2mod::ml::kText);
    CHECK_EQ(desc[0].value.sizeInBytes, 11u);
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
    CHECK_EQ(desc[3].value.sizeInBytes, 4u);
    CHECK(std::memcmp(desc[3].value.localData, "list", 4) == 0);
    CHECK_EQ(desc[4].value.type, aalto2mod::ml::kText);
    CHECK_EQ(desc[4].value.sizeInBytes, 6u);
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

    ::operator delete(vector.begin);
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
    using aalto2mod::ml::fakeDeletedPointers;
    using aalto2mod::ml::fakeDestroyedValues;
    using aalto2mod::ml::fakeDestroyedTrees;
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
    // Every tree was appended, so none was destroyed or released here: the list owns them.
    CHECK(fakeDestroyedTrees().empty());
    CHECK(fakeDeletedPointers().empty());

    for (ptrdiff_t i = 0; i < count; ++i) {
        std::free(list.begin[i]);
    }
    ::operator delete(list.begin);
}

TEST(addModParamDescriptions_rolls_back_the_first_description_when_the_tree_constructor_throws)
{
    using aalto2mod::ml::fakeDeletedPointers;
    using aalto2mod::ml::fakeDestroyedTrees;
    using aalto2mod::ml::fakeTreeCalls;
    aalto2mod::RawVector list{nullptr, nullptr, nullptr};

    // The very first tree, osc/fm's, fails to construct after its raw storage exists.
    CHECK(addDescriptionsWithFailure(list, /*throwOnCall=*/0));

    // The loop stopped at the first description: nothing was built or appended and the
    // list is still the empty vector it was.
    CHECK_EQ(g_propertyTreeCtorCalls, 1);
    CHECK_EQ(g_attemptedHolders.size(), aalto2mod::kDescriptionValueCount);
    CHECK(fakeTreeCalls().empty());
    CHECK(list.begin == nullptr);
    CHECK(list.end == nullptr);
    CHECK(list.cap == nullptr);

    // The raw tree the constructor was handed was released through the table's
    // operatorDelete; it was the one tree allocated.
    CHECK(g_failedTree != nullptr);
    CHECK_EQ(fakeDeletedPointers().size(), size_t{1});
    CHECK_EQ(fakeDeletedPointers()[0], g_failedTree);
    // The constructor threw before completing a tree, so no destructor is run on it; its
    // raw storage is all that is released.
    CHECK(fakeDestroyedTrees().empty());

    // The description's four Values were destroyed, in build order, once each.
    const std::vector<const Value*> expected = expectedDestroyedValues();
    CHECK_EQ(expected.size(), aalto2mod::kDescriptionValueCount);
    checkDestroyedValuesInOrder(expected);
}

TEST(addModParamDescriptions_keeps_earlier_trees_when_a_later_tree_constructor_throws)
{
    using aalto2mod::ml::fakeDeletedPointers;
    using aalto2mod::ml::fakeDestroyedTrees;
    using aalto2mod::ml::fakeTreeCalls;
    aalto2mod::RawVector list{nullptr, nullptr, nullptr};

    // osc/fm is built and appended; osc/am's constructor then throws after allocation.
    CHECK(addDescriptionsWithFailure(list, /*throwOnCall=*/1));

    // osc/fm's tree is in the list and is still the one fakeTreeCalls recorded; the failed
    // tree and the rest of the loop, locks included, never got further.
    CHECK_EQ(g_propertyTreeCtorCalls, 2);
    CHECK_EQ(g_attemptedHolders.size(), aalto2mod::kDescriptionValueCount);
    CHECK_EQ(fakeTreeCalls().size(), size_t{1});
    CHECK_EQ(list.end - list.begin, static_cast<ptrdiff_t>(1));
    CHECK_EQ(list.begin[0], fakeTreeCalls()[0].tree);
    CHECK_EQ(nameOf(fakeTreeCalls()[0]), std::string("osc/fm"));

    // Only the failed tree was released: the appended one belongs to the list now.
    CHECK(g_failedTree != nullptr);
    CHECK(g_failedTree != list.begin[0]);
    CHECK_EQ(fakeDeletedPointers().size(), size_t{1});
    CHECK_EQ(fakeDeletedPointers()[0], g_failedTree);
    CHECK(fakeDestroyedTrees().empty());

    // Both descriptions' Values were destroyed in order: osc/fm's four after its tree was
    // built, then osc/am's four after its constructor threw.
    const std::vector<const Value*> expected = expectedDestroyedValues();
    CHECK_EQ(expected.size(), 2 * aalto2mod::kDescriptionValueCount);
    checkDestroyedValuesInOrder(expected);

    releaseDescriptions(list);
}

TEST(addModParamDescriptions_keeps_earlier_trees_when_a_lock_constructor_throws)
{
    using aalto2mod::ml::fakeDeletedPointers;
    using aalto2mod::ml::fakeDestroyedTrees;
    using aalto2mod::ml::fakeTreeCalls;
    aalto2mod::RawVector list{nullptr, nullptr, nullptr};

    // The first four trees stand — the three parameters and osc/fm's lock — and the
    // second lock's constructor throws after allocation.
    CHECK(addDescriptionsWithFailure(list, /*throwOnCall=*/4));

    const char* const names[] = {
        "osc/fm", "osc/am", "osc/timbre_mod", "osc/fm/lock",
    };
    CHECK_EQ(g_propertyTreeCtorCalls, 5);
    CHECK_EQ(g_attemptedHolders.size(), aalto2mod::kLockDescriptionValueCount);
    CHECK_EQ(fakeTreeCalls().size(), size_t{4});
    CHECK_EQ(list.end - list.begin, static_cast<ptrdiff_t>(4));
    for (size_t i = 0; i < 4 && i < fakeTreeCalls().size(); ++i) {
        CHECK_EQ(list.begin[i], fakeTreeCalls()[i].tree);
        CHECK_EQ(nameOf(fakeTreeCalls()[i]), std::string(names[i]));
    }

    // Only the failed lock's tree was released, not any of the four appended ones.
    CHECK(g_failedTree != nullptr);
    CHECK_EQ(fakeDeletedPointers().size(), size_t{1});
    CHECK_EQ(fakeDeletedPointers()[0], g_failedTree);
    CHECK(fakeDestroyedTrees().empty());
    for (ptrdiff_t i = 0; i < 4; ++i) {
        CHECK(g_failedTree != list.begin[i]);
    }

    // The three parameters' four Values each, the first lock's five and the failed
    // lock's five, in that order.
    const std::vector<const Value*> expected = expectedDestroyedValues();
    CHECK_EQ(
        expected.size(),
        3 * aalto2mod::kDescriptionValueCount + 2 * aalto2mod::kLockDescriptionValueCount
    );
    checkDestroyedValuesInOrder(expected);

    releaseDescriptions(list);
}

TEST(addModParamDescriptions_destroys_the_description_when_operator_new_throws)
{
    using aalto2mod::ml::fakeDeletedPointers;
    using aalto2mod::ml::fakeDestroyedTrees;
    using aalto2mod::ml::fakeTreeCalls;
    aalto2mod::RawVector list{nullptr, nullptr, nullptr};

    // The first tree's allocation fails before any storage exists.
    CHECK(addDescriptionsWithFailure(list, /*throwOnCall=*/-1, /*throwOnNewCall=*/0));

    CHECK_EQ(g_operatorNewCalls, 1);
    CHECK(fakeTreeCalls().empty());
    CHECK(fakeDeletedPointers().empty());
    CHECK(fakeDestroyedTrees().empty());
    CHECK(list.begin == nullptr);
    CHECK(list.end == nullptr);
    CHECK(list.cap == nullptr);

    // The description's four Values were still destroyed through their holders, in build
    // order: the four consecutive Values of one std::array<NamedValue, 4>.
    const std::vector<Value*>& destroyed = aalto2mod::ml::fakeDestroyedValues();
    CHECK_EQ(destroyed.size(), aalto2mod::kDescriptionValueCount);
    for (size_t i = 1; i < destroyed.size(); ++i) {
        CHECK_EQ(
            reinterpret_cast<uintptr_t>(destroyed[i]) -
                reinterpret_cast<uintptr_t>(destroyed[i - 1]),
            sizeof(NamedValue)
        );
    }
}

TEST(addModParamDescriptions_destroys_and_frees_the_tree_when_growing_the_list_throws)
{
    using aalto2mod::ml::fakeTreeCalls;

    // A full list of four entries, holding sentinels that are only pointers: appendDescription
    // would grow it to capacity 8, a 64-byte allocation. Four is the size the plugin's vector
    // has after the three parameters and the first lock; the sentinels are not freed here.
    void** const buffer = static_cast<void**>(::operator new(4 * sizeof(void*)));
    for (size_t i = 0; i < 4; ++i) {
        buffer[i] = reinterpret_cast<void*>(uintptr_t{0x1000} + i);
    }
    aalto2mod::RawVector list{buffer, buffer + 4, buffer + 4};

    const Api base = fakeApi();
    Api api = base;
    // The tree's constructor and destructor, the Values' destructor and the storage
    // release all record into fixed arrays and allocate nothing. Only operatorNew stays
    // the fake's own (malloc, which the injected failure for global ::operator new does
    // not intercept).
    api.propertyTreeCtor = &recordingPropertyTreeCtor;
    api.propertyTreeDtor = &recordingPropertyTreeDtor;
    api.valueDtor = &recordingValueDtor;
    api.operatorDelete = &recordingOperatorDelete;
    clearFakeCalls();
    g_pendingTree = nullptr;
    g_pendingHolderCount = 0;
    g_destroyedHolderCount = 0;
    g_treeEventCount = 0;

    bool threw = false;
    {
        // list is full, so the first append of the run asks the global ::operator new for
        // capacity 8: 8 * sizeof(void*) = 64 bytes, the one allocation that must fail.
        ArmedAllocationFailure armed(8 * sizeof(void*));
        try {
            aalto2mod::addModParamDescriptions(api, &list);
        }
        catch (const std::bad_alloc&) {
            threw = true;
        }
    }

    CHECK(threw);
    CHECK_EQ(g_allocationFailures, 1);

    // The list still holds its four sentinel entries, in the same buffer, untouched: the
    // failed growth moved nothing, freed nothing and did not insert the tree.
    CHECK_EQ(list.begin, buffer);
    CHECK_EQ(list.end, buffer + 4);
    CHECK_EQ(list.cap, buffer + 4);
    for (size_t i = 0; i < 4; ++i) {
        CHECK_EQ(buffer[i], reinterpret_cast<void*>(uintptr_t{0x1000} + i));
    }

    // The tree allocated for the first description was not appended and fakeTreeCalls
    // never saw it. The code under test destroyed the completed tree through the table's
    // propertyTreeDtor (as the plugin's unique_ptr<PropertyTree> deleter would) and only
    // then released its storage through operatorDelete, in that order.
    CHECK(g_pendingTree != nullptr);
    CHECK_EQ(g_treeEventCount, size_t{2});
    if (g_treeEventCount == 2) {
        CHECK(g_treeEvents[0].kind == TreeEventKind::kDestroyed);
        CHECK_EQ(g_treeEvents[0].tree, g_pendingTree);
        CHECK(g_treeEvents[1].kind == TreeEventKind::kDeleted);
        CHECK_EQ(g_treeEvents[1].tree, g_pendingTree);
    }
    CHECK(fakeTreeCalls().empty());

    // Its four Values had already been destroyed, in build order, before the append failed.
    CHECK_EQ(g_pendingHolderCount, aalto2mod::kDescriptionValueCount);
    CHECK_EQ(g_destroyedHolderCount, aalto2mod::kDescriptionValueCount);
    for (size_t i = 0; i < g_pendingHolderCount && i < g_destroyedHolderCount; ++i) {
        CHECK_EQ(g_destroyedHolders[i], g_pendingHolders[i]);
    }

    if (list.begin == buffer) {
        ::operator delete(buffer);
    }
    else {
        // Only reachable if the injected failure did not fire: the sentinels moved to the
        // grown buffer and the appended trees are malloc pointers after them.
        for (void** entry = list.begin + 4; entry != list.end; ++entry) {
            std::free(*entry);
        }
        ::operator delete(list.begin);
    }
}

TEST(fakeApi_records_tree_destruction_and_storage_release)
{
    using aalto2mod::ml::fakeDeletedPointers;
    using aalto2mod::ml::fakeDestroyedTrees;
    const Api api = fakeApi();
    clearFakeCalls();

    void* const tree = api.operatorNew(aalto2mod::b203::kPropertyTreeSize);
    api.propertyTreeDtor(tree);
    api.operatorDelete(tree);

    // The fake destructor records the tree and leaves the storage to operatorDelete, which
    // records it and frees the malloc memory.
    CHECK_EQ(fakeDestroyedTrees().size(), size_t{1});
    CHECK_EQ(fakeDestroyedTrees()[0], tree);
    CHECK_EQ(fakeDeletedPointers().size(), size_t{1});
    CHECK_EQ(fakeDeletedPointers()[0], tree);

    // clearFakeCalls forgets both records.
    clearFakeCalls();
    CHECK(fakeDestroyedTrees().empty());
    CHECK(fakeDeletedPointers().empty());
}

TEST(pluginApi_uses_the_verified_property_tree_destructor)
{
    // No plugin is loaded in the unit tests, so pluginImageBase() is 0 and every entry is
    // its unslid address. 0x1add4c is __ZN2ml12PropertyTreeD1Ev, the complete object
    // destructor that shares its address with Tree<Value>::~Tree.
    const aalto2mod::ml::Api& api = aalto2mod::ml::pluginApi();
    CHECK_EQ(reinterpret_cast<uintptr_t>(api.propertyTreeDtor), uintptr_t{0x1add4c});
}
