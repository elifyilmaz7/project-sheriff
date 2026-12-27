// A very small test framework for the server tests (no library to download).
//
//   #define TEST_GROUP "test_storage"      // before the include: the name of the file
//   #include "test_framework.h"
//
//   TEST(test_something) { CHECK(x > 0); CHECK_EQ(answer["ok"], true); CHECK_NEAR(t, 1.0, 0.1); }
//
// A failed check ends the test with the file, the line and both values. See test_main.cpp for running them.
#pragma once

#include <functional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"

namespace testing {

using json = nlohmann::json;

enum class Expect {
    PASS,
    FAIL,  // known problem: the test must fail; if it passes, the mark has to be removed
    SKIP   // not run
};

struct TestCase {
    std::string name;  // "test_storage::test_summary"
    std::function<void()> body;
    Expect expect = Expect::PASS;
    std::string reason;  // why it is expected to fail or skipped
};

inline std::vector<TestCase>& all_tests() {
    static std::vector<TestCase> tests;
    return tests;
}

struct Register {
    Register(const std::string& group, const std::string& name, std::function<void()> body,
             Expect expect = Expect::PASS, const std::string& reason = "") {
        all_tests().push_back({group + "::" + name, std::move(body), expect, reason});
    }
};

// A check that did not hold. Other exceptions are errors of the test or of the program.
struct CheckFailed : std::runtime_error {
    using std::runtime_error::runtime_error;
};

[[noreturn]] inline void fail(const char* file, int line, const std::string& text) {
    throw CheckFailed(std::string(file) + ":" + std::to_string(line) + ": " + text);
}

// Both sides are compared as JSON values, so 50 and 50.0 are equal, and true and 1 are not
inline void check_eq(const char* file, int line, const char* text, const json& a, const json& b) {
    if (!(a == b)) fail(file, line, std::string(text) + "\n      got:      " + a.dump() + "\n      expected: " + b.dump());
}

inline void check_near(const char* file, int line, const char* text, double a, double b, double tolerance) {
    if (!(a >= b - tolerance && a <= b + tolerance))
        fail(file, line, std::string(text) + "\n      got:      " + std::to_string(a) + "\n      expected: " +
                             std::to_string(b) + " +- " + std::to_string(tolerance));
}

inline void check_between(const char* file, int line, const char* text, double low, double a, double high) {
    if (!(a >= low && a <= high))
        fail(file, line, std::string(text) + "\n      got:      " + std::to_string(a) + "\n      expected: " +
                             std::to_string(low) + " ... " + std::to_string(high));
}

}  // namespace testing

#define CHECK(...) \
    do { if (!(__VA_ARGS__)) ::testing::fail(__FILE__, __LINE__, "CHECK(" #__VA_ARGS__ ")"); } while (0)
// Same, with an extra text that helps to understand the failure
#define CHECK_MSG(cond, message) \
    do { if (!(cond)) ::testing::fail(__FILE__, __LINE__, std::string("CHECK(" #cond ")  ") + (message)); } while (0)
#define CHECK_EQ(a, ...) ::testing::check_eq(__FILE__, __LINE__, "CHECK_EQ(" #a ", " #__VA_ARGS__ ")", a, __VA_ARGS__)
#define CHECK_NEAR(a, b, tolerance) \
    ::testing::check_near(__FILE__, __LINE__, "CHECK_NEAR(" #a ", " #b ")", a, b, tolerance)
// low <= a <= high
#define CHECK_BETWEEN(low, a, high) \
    ::testing::check_between(__FILE__, __LINE__, "CHECK_BETWEEN(" #low ", " #a ", " #high ")", low, a, high)

#define TEST(name)                                                         \
    static void name();                                                    \
    static const ::testing::Register register_##name(TEST_GROUP, #name, name); \
    static void name()

// strict: the test fails the run when it unexpectedly passes
#define TEST_EXPECTED_TO_FAIL(name, reason)                                                                  \
    static void name();                                                                                      \
    static const ::testing::Register register_##name(TEST_GROUP, #name, name, ::testing::Expect::FAIL, reason); \
    static void name()

#define TEST_SKIPPED(name, reason) \
    static const ::testing::Register register_##name(TEST_GROUP, #name, [] {}, ::testing::Expect::SKIP, reason)
