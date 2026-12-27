#define AALTO2MOD_TEST_NO_MAIN
#include "test_main.cpp"

#include "fake_api.hpp"
#include "move_list.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <new>
#include <string>
#include <vector>

// The plugin's memory is faked below, and the one offset of the view that is read here
// is written out on purpose instead of being taken from aalto_build.hpp: these tests
// are only worth something if they can disagree with the address table.

namespace {

using aalto2mod::LogSink;
using aalto2mod::MoveList;
using aalto2mod::ml::Path;
using Lines = std::vector<std::string>;

// Where the view holds the move list: the PopupsLayer at +0x6e8 of the view keeps it
// at its own +0x5f0.
constexpr size_t kViewMoveListOffset = 0xcd8;

// The last byte of a path, one of the six that ml::runtimePath leaves as it finds them.
constexpr size_t kPathLastByte = 0x7f;

// The names a test gives the elements of a list.
constexpr const char* const kKnown[] = {
    "seq/loop", "osc/pitch", "osc/mod_out", "gate/level", "out/gain",
    "osc/am",   "osc/timbre_mod", "osc/fm",
};

// True when `element` is exactly the path of the text `name`.
bool isPath(const Path& element, const char* name)
{
    const Path path = aalto2mod::ml::makePath(name);
    return element.size == path.size &&
           std::memcmp(element.elements, path.elements, path.size * sizeof path.elements[0]) == 0;
}

// What the list holds, in order: the name of each element among kKnown, "?" for any
// other path. Only for a list whose pointers are in order.
std::vector<std::string> contents(const MoveList& list)
{
    std::vector<std::string> out;
    for (const Path* element = list.begin; element != list.end; ++element) {
        std::string name = "?";
        for (const char* known : kKnown) {
            if (isPath(*element, known)) {
                name = known;
                break;
            }
        }
        out.push_back(name);
    }
    return out;
}

// A list as makeWidgets leaves it — the paths of `names`, in order, in one buffer from
// ::operator new with room for `capacity` of them — and the object that frees the
// buffer, whichever buffer the list points at when the test ends.
class StockList {
public:
    StockList(std::initializer_list<const char*> names, size_t capacity) :
        list_{nullptr, nullptr, nullptr}
    {
        auto* const buffer = static_cast<Path*>(::operator new(capacity * sizeof(Path)));
        Path* end = buffer;
        for (const char* name : names) {
            *end = aalto2mod::ml::makePath(name);
            // ml::runtimePath leaves the last six bytes of a path as it found them, and
            // for the stock list that is the stack. Something recognisable goes there:
            // an element the hook moves has to keep it.
            reinterpret_cast<unsigned char*>(end)[kPathLastByte] = 0xa5;
            ++end;
        }
        list_ = MoveList{buffer, end, buffer + capacity};
    }
    ~StockList()
    {
        ::operator delete(list_.begin);
    }
    StockList(const StockList&) = delete;
    StockList& operator=(const StockList&) = delete;

    MoveList& get()
    {
        return list_;
    }

private:
    MoveList list_;
};

// True when the three pointers of two lists are the same.
bool samePointers(const MoveList& a, const MoveList& b)
{
    return a.begin == b.begin && a.end == b.end && a.cap == b.cap;
}

// The size of a list, in elements.
ptrdiff_t sizeOf(const MoveList& list)
{
    return list.end - list.begin;
}

} // namespace

TEST(addModParamsToMoveList_puts_the_mod_parameters_after_the_last_oscillator_parameter)
{
    StockList stock({"seq/loop", "osc/pitch", "osc/mod_out", "gate/level"}, 4);
    const Path* const oldBegin = stock.get().begin;
    std::vector<std::string> lines;
    const LogSink log = [&](const std::string& line) { lines.push_back(line); };

    aalto2mod::addModParamsToMoveList(aalto2mod::ml::fakeApi(), &stock.get(), log);

    // From left to right on the panel, between the oscillator's own parameters and the
    // gate's.
    CHECK_EQ(
        contents(stock.get()),
        (Lines{
            "seq/loop", "osc/pitch", "osc/mod_out", "osc/am", "osc/timbre_mod", "osc/fm",
            "gate/level"
        })
    );
    CHECK_EQ(sizeOf(stock.get()), ptrdiff_t{7});
    // The list was full, so its elements went to a new buffer with twice the room, as
    // libc++ grows a vector.
    CHECK(stock.get().begin != oldBegin);
    CHECK_EQ(stock.get().cap - stock.get().begin, ptrdiff_t{8});
    // The stock elements moved as they were, down to the byte runtimePath never writes.
    for (ptrdiff_t i = 0; i < sizeOf(stock.get()); ++i) {
        if (i == 3 || i == 4 || i == 5) {
            continue; // the ones added
        }
        CHECK_EQ(
            reinterpret_cast<const unsigned char*>(stock.get().begin + i)[kPathLastByte], 0xa5
        );
    }
    CHECK_EQ(
        lines,
        (Lines{
            "move-list: added osc/am, osc/timbre_mod, osc/fm after osc/mod_out: 4 -> 7 params"
        })
    );
}

TEST(addModParamsToMoveList_grows_the_list_as_libcxx_does)
{
    // Room for three more, and still a new buffer: a vector that has to reallocate
    // grows to twice its capacity, not to what fits.
    StockList stock({"seq/loop", "osc/pitch", "osc/mod_out", "gate/level", "out/gain"}, 8);
    std::vector<std::string> lines;
    const LogSink log = [&](const std::string& line) { lines.push_back(line); };

    aalto2mod::addModParamsToMoveList(aalto2mod::ml::fakeApi(), &stock.get(), log);

    CHECK_EQ(sizeOf(stock.get()), ptrdiff_t{8});
    CHECK_EQ(stock.get().cap - stock.get().begin, ptrdiff_t{16});
    CHECK_EQ(
        contents(stock.get()),
        (Lines{
            "seq/loop",      "osc/pitch", "osc/mod_out", "osc/am", "osc/timbre_mod",
            "osc/fm",        "gate/level", "out/gain"
        })
    );
}

TEST(addModParamsToMoveList_adds_nothing_twice)
{
    StockList stock({"osc/mod_out", "gate/level"}, 2);
    std::vector<std::string> lines;
    const LogSink log = [&](const std::string& line) { lines.push_back(line); };
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();

    aalto2mod::addModParamsToMoveList(api, &stock.get(), log);
    const MoveList afterFirst = stock.get();
    lines.clear();

    aalto2mod::addModParamsToMoveList(api, &stock.get(), log);

    // The same buffer, the same elements, and one line saying so.
    CHECK(samePointers(stock.get(), afterFirst));
    CHECK_EQ(sizeOf(stock.get()), ptrdiff_t{5});
    CHECK_EQ(
        lines,
        (Lines{
            "move-list: the mod parameters are in the 5 params already; nothing added"
        })
    );
}

TEST(addModParamsToMoveList_adds_only_what_the_list_lacks)
{
    // The timbre route stands somewhere else in this list: it stays there, and only the
    // other two go after osc/mod_out.
    StockList stock({"osc/mod_out", "gate/level", "osc/timbre_mod"}, 4);
    std::vector<std::string> lines;
    const LogSink log = [&](const std::string& line) { lines.push_back(line); };

    aalto2mod::addModParamsToMoveList(aalto2mod::ml::fakeApi(), &stock.get(), log);

    CHECK_EQ(
        contents(stock.get()),
        (Lines{
            "osc/mod_out", "osc/am", "osc/fm", "gate/level", "osc/timbre_mod"
        })
    );
    CHECK_EQ(
        lines,
        (Lines{"move-list: added osc/am, osc/fm after osc/mod_out: 3 -> 5 params"})
    );
}

TEST(addModParamsToMoveList_leaves_a_list_without_osc_mod_out_as_it_is)
{
    StockList stock({"seq/loop", "gate/level"}, 4);
    const MoveList before = stock.get();
    std::vector<std::string> lines;
    const LogSink log = [&](const std::string& line) { lines.push_back(line); };

    aalto2mod::addModParamsToMoveList(aalto2mod::ml::fakeApi(), &stock.get(), log);

    CHECK(samePointers(stock.get(), before));
    CHECK_EQ(
        contents(stock.get()), (Lines{"seq/loop", "gate/level"})
    );
    CHECK_EQ(
        lines,
        (Lines{"move-list: none of the 2 params is osc/mod_out; nothing added"})
    );
}

TEST(addModParamsToMoveList_leaves_an_empty_list_alone)
{
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();
    std::vector<std::string> lines;
    const LogSink log = [&](const std::string& line) { lines.push_back(line); };
    MoveList empty{nullptr, nullptr, nullptr};

    aalto2mod::addModParamsToMoveList(api, &empty, log);
    // A list pointer that points at nothing is no list to say something about.
    aalto2mod::addModParamsToMoveList(api, nullptr, log);

    CHECK(samePointers(empty, MoveList{nullptr, nullptr, nullptr}));
    CHECK_EQ(
        lines,
        (Lines{"move-list: no list of parameters to add to; nothing added"})
    );
}

TEST(addModParamsToMoveList_leaves_a_list_with_impossible_pointers_as_it_is)
{
    // Three paths of storage that nobody owns and nothing initializes: the rows below
    // only point at it, for a list must never be read through such pointers.
    static Path storage[3];
    Path* const p = storage;
    // No buffer where the others say there is one, a size below zero, a capacity below
    // the size.
    const MoveList broken[] = {
        MoveList{nullptr, p + 2, p + 3},
        MoveList{p, nullptr, p + 3},
        MoveList{p, p + 2, nullptr},
        MoveList{p + 2, p, p + 3},
        MoveList{p, p + 3, p + 2},
    };
    std::vector<std::string> lines;
    const LogSink log = [&](const std::string& line) { lines.push_back(line); };

    for (const MoveList& pointers : broken) {
        MoveList list = pointers;
        aalto2mod::addModParamsToMoveList(aalto2mod::ml::fakeApi(), &list, log);
        // Untouched, so that nothing is ever freed or read through them, and one line
        // says why.
        CHECK(samePointers(list, pointers));
    }
    CHECK_EQ(lines.size(), sizeof broken / sizeof broken[0]);
}

TEST(addModParamsToMoveList_leaves_a_list_that_does_not_span_whole_paths_as_it_is)
{
    // Addresses that are non-null and in order, but not aligned for a path or not spanning
    // whole ml::Path elements: a begin one byte in, an end or a capacity in the middle of
    // a path. Such a list was not made by the plugin's vector, and measuring it by pointer
    // subtraction would leave a remainder.
    alignas(Path) unsigned char storage[3 * sizeof(Path)] = {};
    auto* const bytes = storage;
    const auto at = [bytes](size_t offset) { return reinterpret_cast<Path*>(bytes + offset); };
    const MoveList broken[] = {
        // begin one byte into a path: the spans are whole paths, but no Path stands there.
        MoveList{at(1), at(1 + sizeof(Path)), at(1 + 2 * sizeof(Path))},
        // end in the middle of the first path, capacity in the middle of the last.
        MoveList{at(0), at(sizeof(Path) / 2), at(2 * sizeof(Path) - 1)},
        // begin and end whole, capacity one byte past a whole path.
        MoveList{at(0), at(sizeof(Path)), at(2 * sizeof(Path) + 1)},
        // end one byte into the second path, capacity one byte into the third.
        MoveList{at(0), at(sizeof(Path) + 1), at(2 * sizeof(Path) + 1)},
    };
    std::vector<std::string> lines;
    const LogSink log = [&](const std::string& line) { lines.push_back(line); };

    for (const MoveList& pointers : broken) {
        MoveList list = pointers;
        aalto2mod::addModParamsToMoveList(aalto2mod::ml::fakeApi(), &list, log);
        // Untouched, so that nothing is ever read through them, allocated or freed.
        CHECK(samePointers(list, pointers));
    }
    CHECK_EQ(lines.size(), sizeof broken / sizeof broken[0]);
    for (const std::string& line : lines) {
        CHECK_EQ(line, std::string("move-list: no list of parameters to add to; nothing added"));
    }
}

TEST(addModParamsToMoveList_rejects_a_list_whose_growth_would_overflow_size_t)
{
    // A small real list, osc/mod_out then gate/level, whose capacity pointer claims a span
    // too large to double: 2^63 bytes, half the address space and a whole number of
    // paths, so the span passes the shape checks. Twice its capacity times sizeof(Path)
    // would wrap size_t, so an unchecked allocation would come out tiny. The capacity is a
    // synthetic address: the walk reads only begin to end, and the list must be rejected
    // before anything is allocated, freed or read through it.
    Path storage[2] = {
        aalto2mod::ml::makePath("osc/mod_out"), aalto2mod::ml::makePath("gate/level")
    };
    const uintptr_t beginAt = reinterpret_cast<uintptr_t>(storage);
    const uintptr_t hugeCapAt = beginAt + (uintptr_t{1} << 63);
    const MoveList pointers{storage, storage + 2, reinterpret_cast<Path*>(hugeCapAt)};
    MoveList list = pointers;
    std::vector<std::string> lines;
    const LogSink log = [&](const std::string& line) { lines.push_back(line); };

    // The address survives the trip into the list as it is, so the rejection below is the
    // growth guard's and not the shape checks': the span is a whole number of paths, in
    // order and aligned.
    CHECK_EQ(reinterpret_cast<uintptr_t>(pointers.cap), hugeCapAt);
    CHECK_EQ((hugeCapAt - beginAt) % sizeof(Path), uintptr_t{0});

    aalto2mod::addModParamsToMoveList(aalto2mod::ml::fakeApi(), &list, log);

    // Untouched, with the rejection line an impossible list gets.
    CHECK(samePointers(list, pointers));
    CHECK_EQ(
        lines,
        (Lines{"move-list: no list of parameters to add to; nothing added"})
    );
}

TEST(addModParamsToMoveList_takes_a_path_of_no_path_size_as_no_match)
{
    StockList stock({"osc/mod_out", "gate/level"}, 2);
    // A size beyond the 15 elements a path has room for. It is compared without reading
    // past the element...
    reinterpret_cast<unsigned char*>(stock.get().begin)[offsetof(Path, size)] = 200;
    const MoveList before = stock.get();
    std::vector<std::string> lines;
    const LogSink log = [&](const std::string& line) { lines.push_back(line); };

    aalto2mod::addModParamsToMoveList(aalto2mod::ml::fakeApi(), &stock.get(), log);

    // ... so it is not osc/mod_out, and there is nothing to add after.
    CHECK(samePointers(stock.get(), before));
    CHECK_EQ(
        lines,
        (Lines{"move-list: none of the 2 params is osc/mod_out; nothing added"})
    );
}

TEST(addModParamsToViewMoveList_finds_the_list_in_the_view)
{
    // A view as far as the list's last byte, filled with a pattern where nothing should
    // be written.
    std::vector<unsigned char> view(kViewMoveListOffset + 3 * sizeof(void*), 0x5a);
    StockList stock({"osc/mod_out", "gate/level"}, 2);
    std::memcpy(view.data() + kViewMoveListOffset, &stock.get(), sizeof(MoveList));
    std::vector<std::string> lines;
    const LogSink log = [&](const std::string& line) { lines.push_back(line); };

    aalto2mod::addModParamsToViewMoveList(aalto2mod::ml::fakeApi(), view.data(), log);

    MoveList inView{};
    std::memcpy(&inView, view.data() + kViewMoveListOffset, sizeof inView);
    CHECK_EQ(sizeOf(inView), ptrdiff_t{5});
    CHECK_EQ(
        contents(inView),
        (Lines{"osc/mod_out", "osc/am", "osc/timbre_mod", "osc/fm", "gate/level"})
    );
    // Nothing outside the three pointers was written.
    bool patternIntact = true;
    for (size_t i = 0; i < kViewMoveListOffset; ++i) {
        patternIntact = patternIntact && view[i] == 0x5a;
    }
    CHECK(patternIntact);
    CHECK_EQ(
        lines,
        (Lines{
            "move-list: added osc/am, osc/timbre_mod, osc/fm after osc/mod_out: 2 -> 5 params"
        })
    );
    // The old buffer was released by the function; this one is the list's now.
    stock.get() = inView;
}

TEST(addModParamsToViewMoveList_adds_nothing_to_a_view_without_a_list)
{
    std::vector<unsigned char> view(kViewMoveListOffset + 3 * sizeof(void*), 0);
    std::vector<std::string> lines;
    const LogSink log = [&](const std::string& line) { lines.push_back(line); };
    const aalto2mod::ml::Api api = aalto2mod::ml::fakeApi();

    aalto2mod::addModParamsToViewMoveList(api, view.data(), log);
    aalto2mod::addModParamsToViewMoveList(api, nullptr, log);

    // Nothing was written to the view.
    bool allZero = true;
    for (const unsigned char byte : view) {
        allZero = allZero && byte == 0;
    }
    CHECK(allZero);
    CHECK_EQ(
        lines,
        (Lines{
            "move-list: no list of parameters to add to; nothing added",
            "move-list: no list of parameters to add to; nothing added",
        })
    );
}
