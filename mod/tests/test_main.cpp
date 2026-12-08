// Unit-test harness for aalto2mod: TEST, CHECK, CHECK_EQ, CHECK_NEAR, readFile and main().
//
// Every test file is compiled as its own translation unit and begins with
//
//     #define AALTO2MOD_TEST_NO_MAIN
//     #include "test_main.cpp"
//
// so that the macros below are in scope; see log_tests.cpp. This file is compiled on
// its own as well, and that copy is the only one that defines main().
//
// Output: one line, followed by the values involved, for every failing check, and a
// last line "PASSED n FAILED m". n and m count tests, not checks: a test fails as soon
// as one of its checks fails or it throws. The exit status is 1 when m > 0, else 0.

#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <fstream>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

namespace aalto2mod::test {

// ---- Tests ---------------------------------------------------------------------------------

using TestFn = void (*)();

inline std::vector<std::pair<const char*, TestFn>>& registry()
{
    static std::vector<std::pair<const char*, TestFn>> tests;
    return tests;
}

inline bool registerTest(const char* name, TestFn run)
{
    registry().emplace_back(name, run);
    return true;
}

// ---- Reporting -----------------------------------------------------------------------------

struct Tally {
    int passed = 0;
    int failed = 0;
};

inline Tally& tally()
{
    static Tally value;
    return value;
}

// The test that is running, or nullptr outside a test, and whether it has failed yet.
inline const char*& runningTest()
{
    static const char* name = nullptr;
    return name;
}

inline bool& runningTestHasFailed()
{
    static bool failed = false;
    return failed;
}

inline std::string at(const char* file, int line)
{
    const char* slash = std::strrchr(file, '/');
    return (slash == nullptr ? file : slash + 1) + std::string(":") + std::to_string(line);
}

// Marks the running test as failed and prints the reason. Flushed at once, so the
// message survives a later crash in the same process.
inline void fail(const std::string& where, const std::string& detail)
{
    runningTestHasFailed() = true;
    const char* name = runningTest();
    std::printf(
        "FAIL %s %s: %s\n", name != nullptr ? name : "<outside any test>", where.c_str(),
        detail.c_str()
    );
    std::fflush(stdout);
}

// A string with escapes for the characters that would otherwise break the line, cut
// after kMaxShown characters so that a large buffer cannot flood the output.
inline std::string quote(std::string_view text)
{
    constexpr size_t kMaxShown = 200;
    std::string out = "\"";
    size_t shown = 0;
    for (; shown < text.size() && shown < kMaxShown; ++shown) {
        const char c = text[shown];
        switch (c) {
            case '"':
                out += "\\\"";
                break;
            case '\\':
                out += "\\\\";
                break;
            case '\n':
                out += "\\n";
                break;
            case '\r':
                out += "\\r";
                break;
            case '\t':
                out += "\\t";
                break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char escaped[8];
                    std::snprintf(
                        escaped, sizeof escaped, "\\x%02x", static_cast<unsigned char>(c)
                    );
                    out += escaped;
                }
                else {
                    out += c;
                }
        }
    }
    if (shown < text.size()) {
        out += "\" + " + std::to_string(text.size() - shown) + " more bytes";
    }
    else {
        out += '"';
    }
    return out;
}

template <class T>
inline constexpr bool kIsCharPointer =
    std::is_pointer_v<T> && std::is_same_v<std::remove_cv_t<std::remove_pointer_t<T>>, char>;

// Renders one value for a failure message: strings quoted and escaped, pointers as
// addresses, floats with enough digits to tell neighbouring values apart, signed
// integers in decimal and unsigned ones in decimal and hexadecimal.
template <class T> inline std::string show(const T& value)
{
    if constexpr (std::is_same_v<T, bool>) {
        return value ? "true" : "false";
    }
    else if constexpr (std::is_floating_point_v<T>) {
        char text[64];
        std::snprintf(
            text, sizeof text, "%.*g", std::numeric_limits<T>::max_digits10,
            static_cast<double>(value)
        );
        return text;
    }
    else if constexpr (std::is_integral_v<T>) {
        if constexpr (std::is_signed_v<T>) {
            return std::to_string(value);
        }
        else {
            char text[48];
            std::snprintf(
                text, sizeof text, "%llu (0x%llx)", static_cast<unsigned long long>(value),
                static_cast<unsigned long long>(value)
            );
            return text;
        }
    }
    else if constexpr (std::is_same_v<T, std::nullptr_t>) {
        return "nullptr";
    }
    else if constexpr (kIsCharPointer<T>) {
        return value == nullptr ? "nullptr" : quote(value);
    }
    else if constexpr (std::is_pointer_v<T>) {
        char text[32];
        std::snprintf(text, sizeof text, "%p", reinterpret_cast<const void*>(value));
        return text;
    }
    else if constexpr (std::is_convertible_v<const T&, std::string_view>) {
        return quote(std::string_view(value));
    }
    else {
        return "<" + std::string(typeid(T).name()) + ">";
    }
}

inline void check(const char* file, int line, const char* expression, bool holds)
{
    if (!holds) {
        fail(at(file, line), std::string("CHECK(") + expression + ") is false");
    }
}

template <class A, class B>
inline void
checkEq(const char* file, int line, const char* aText, const A& a, const char* bText, const B& b)
{
    if (a == b)
        return;
    fail(
        at(file, line), std::string("CHECK_EQ(") + aText + ", " + bText + "):\n  " + aText + " = " +
                            show(a) + "\n  " + bText + " = " + show(b)
    );
}

template <class A, class B, class Tolerance>
inline void checkNear(
    const char* file, int line, const char* aText, const A& a, const char* bText, const B& b,
    const char* toleranceText, const Tolerance& tolerance
)
{
    const double difference = std::fabs(static_cast<double>(a) - static_cast<double>(b));
    if (difference <= static_cast<double>(tolerance))
        return;
    fail(
        at(file, line), std::string("CHECK_NEAR(") + aText + ", " + bText + ", " + toleranceText +
                            "): |" + aText + " - " + bText + "| = " + show(difference) +
                            ", allowed at most " + show(tolerance) + "\n  " + aText + " = " +
                            show(a) + "\n  " + bText + " = " + show(b)
    );
}

// ---- Helpers -------------------------------------------------------------------------------

// The whole file, byte for byte. Throws std::runtime_error when it cannot be read.
inline std::string readFile(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        throw std::runtime_error("readFile: cannot open " + path);
    }
    std::string content((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (file.bad()) {
        throw std::runtime_error("readFile: cannot read " + path);
    }
    return content;
}

// ---- Runner --------------------------------------------------------------------------------

inline void runAll()
{
    for (const auto& [name, run] : registry()) {
        runningTest() = name;
        runningTestHasFailed() = false;
        try {
            run();
        }
        catch (const std::exception& e) {
            fail("<exception>", std::string("threw std::exception: ") + e.what());
        }
        catch (...) {
            fail("<exception>", "threw an exception that is not a std::exception");
        }
        ++(runningTestHasFailed() ? tally().failed : tally().passed);
        runningTest() = nullptr;
    }
}

} // namespace aalto2mod::test

// Tests call readFile(path) unqualified.
using aalto2mod::test::readFile;

// ---- Macros --------------------------------------------------------------------------------

// Defines a test and registers it before main() runs.
#define TEST(name)                                                                                 \
    static void AALTO2MOD_TEST_BODY_##name();                                                      \
    [[maybe_unused]] static const bool AALTO2MOD_TEST_ENTRY_##name =                               \
        ::aalto2mod::test::registerTest(#name, &AALTO2MOD_TEST_BODY_##name);                       \
    static void AALTO2MOD_TEST_BODY_##name()

// Passes when `condition` is true.
#define CHECK(condition)                                                                           \
    ::aalto2mod::test::check(__FILE__, __LINE__, #condition, static_cast<bool>(condition))

// Passes when `a == b`. Works for strings, pointers, integers and floats.
#define CHECK_EQ(a, b) ::aalto2mod::test::checkEq(__FILE__, __LINE__, #a, a, #b, b)

// Passes when |a - b| <= tolerance.
#define CHECK_NEAR(a, b, tolerance)                                                                \
    ::aalto2mod::test::checkNear(__FILE__, __LINE__, #a, a, #b, b, #tolerance, tolerance)

#ifndef AALTO2MOD_TEST_NO_MAIN

int main()
{
    ::aalto2mod::test::runAll();
    const ::aalto2mod::test::Tally tally = ::aalto2mod::test::tally();
    std::printf("PASSED %d FAILED %d\n", tally.passed, tally.failed);
    return tally.failed > 0 ? 1 : 0;
}

#endif // AALTO2MOD_TEST_NO_MAIN
