#pragma once

// A small test harness: TEST(Suite, name) { CHECK(...); REQUIRE(...); }
// Run all tests with `tview_tests`, one suite with `tview_tests Suite`, one test with `tview_tests Suite.name`.

#include <wx/string.h>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace Test {

struct Case {
    const char *suite;
    const char *name;
    void (*run)();
};
std::vector<Case> &registry();
struct Registrar {
    Registrar(const char *suite, const char *name, void (*run)()) { registry().push_back({suite, name, run}); }
};

struct Failure {}; // stops the current test after a failed REQUIRE
struct Skip {
    std::string reason;
};
void fail(const char *file, int line, const std::string &message);

inline std::string show(const wxString &value) { return "\"" + value.utf8_string() + "\""; }
inline std::string show(const char *value) { return std::string("\"") + value + "\""; }
inline std::string show(const std::string &value) { return "\"" + value + "\""; }
inline std::string show(bool value) { return value ? "true" : "false"; }
template <typename T> std::string show(const T &value) {
    if constexpr (std::is_arithmetic_v<T>) {
        std::ostringstream out;
        out << value;
        return out.str();
    } else if constexpr (std::is_enum_v<T>) {
        return std::to_string(static_cast<long long>(value));
    } else {
        return "(value)";
    }
}

// The scratch folder of the running test, removed afterwards.
wxString tempDir();
// Runs the event loop until `done` returns true or `timeoutMs` passes.
bool waitFor(const std::function<bool()> &done, int timeoutMs = 5000);

} // namespace Test

#define TVIEW_TEST_CONCAT2(a, b) a##b
#define TVIEW_TEST_CONCAT(a, b) TVIEW_TEST_CONCAT2(a, b)
#define TEST(Suite, Name)                                                                                   \
    static void TVIEW_TEST_CONCAT(test_##Suite##_, Name)();                                                 \
    static Test::Registrar TVIEW_TEST_CONCAT(reg_##Suite##_, Name)(#Suite, #Name, &TVIEW_TEST_CONCAT(test_##Suite##_, Name)); \
    static void TVIEW_TEST_CONCAT(test_##Suite##_, Name)()

#define CHECK(cond)                                                       \
    do {                                                                  \
        if (!(cond)) Test::fail(__FILE__, __LINE__, "CHECK(" #cond ")"); \
    } while (0)
#define REQUIRE(cond)                                                       \
    do {                                                                    \
        if (!(cond)) {                                                      \
            Test::fail(__FILE__, __LINE__, "REQUIRE(" #cond ")");          \
            throw Test::Failure{};                                          \
        }                                                                   \
    } while (0)
#define CHECK_EQ(actual, expected)                                                                                   \
    do {                                                                                                             \
        const auto tview_a = (actual);                                                                               \
        const auto tview_e = (expected);                                                                             \
        if (!(tview_a == tview_e))                                                                                   \
            Test::fail(__FILE__, __LINE__,                                                                           \
                       "CHECK_EQ(" #actual ", " #expected "): " + Test::show(tview_a) + " != " + Test::show(tview_e)); \
    } while (0)
#define CHECK_THROWS(expr)                                                                     \
    do {                                                                                       \
        bool tview_threw = false;                                                              \
        try {                                                                                  \
            (void)(expr);                                                                      \
        } catch (...) {                                                                        \
            tview_threw = true;                                                                \
        }                                                                                      \
        if (!tview_threw) Test::fail(__FILE__, __LINE__, "CHECK_THROWS(" #expr "): no exception"); \
    } while (0)
#define SKIP(reason) throw Test::Skip{reason}
