#pragma once

#include <cmath>
#include <exception>
#include <functional>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace cmtest {

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

inline int& currentFailures() {
    static int failures = 0;
    return failures;
}

struct Registrar {
    Registrar(const char* name, std::function<void()> fn) {
        registry().push_back(TestCase{name, std::move(fn)});
    }
};

inline void fail(const char* file, int line, const std::string& msg) {
    ++currentFailures();
    std::cerr << "  [FAIL] " << file << ":" << line << " — " << msg << "\n";
}

inline int runAllTests() {
    int passed = 0;
    int failed = 0;
    const auto& tests = registry();
    std::cout << "Running " << tests.size() << " tests...\n";
    for (const auto& t : tests) {
        currentFailures() = 0;
        try {
            t.fn();
        } catch (const std::exception& ex) {
            fail(__FILE__, __LINE__, std::string("Uncaught exception: ") + ex.what());
        } catch (...) {
            fail(__FILE__, __LINE__, "Uncaught unknown exception");
        }
        if (currentFailures() == 0) {
            ++passed;
            std::cout << "  [PASS] " << t.name << "\n";
        } else {
            ++failed;
            std::cout << "  [FAIL] " << t.name << " (" << currentFailures() << " assertion(s) failed)\n";
        }
    }
    std::cout << "Summary: " << passed << " passed, " << failed << " failed.\n";
    return failed == 0 ? 0 : 1;
}

} // namespace cmtest

#define CM_TEST(test_name)                                                     \
    static void test_name();                                                   \
    static cmtest::Registrar cm_reg_##test_name(#test_name, test_name);        \
    static void test_name()

#define CM_EXPECT_TRUE(cond)                                                   \
    do {                                                                       \
        if (!(cond)) {                                                         \
            cmtest::fail(__FILE__, __LINE__, "Expected TRUE: " #cond);         \
        }                                                                      \
    } while (0)

#define CM_EXPECT_FALSE(cond)                                                  \
    do {                                                                       \
        if ((cond)) {                                                          \
            cmtest::fail(__FILE__, __LINE__, "Expected FALSE: " #cond);        \
        }                                                                      \
    } while (0)

#define CM_EXPECT_EQ(actual, expected)                                         \
    do {                                                                       \
        const auto& cm_a_ = (actual);                                          \
        const auto& cm_e_ = (expected);                                        \
        if (!(cm_a_ == cm_e_)) {                                               \
            cmtest::fail(__FILE__, __LINE__,                                   \
                         "Expected EQUAL: " #actual " == " #expected);         \
        }                                                                      \
    } while (0)

#define CM_EXPECT_NEAR(actual, expected, eps)                                  \
    do {                                                                       \
        const double cm_a_ = static_cast<double>(actual);                      \
        const double cm_e_ = static_cast<double>(expected);                    \
        const double cm_eps_ = static_cast<double>(eps);                       \
        if (std::fabs(cm_a_ - cm_e_) > cm_eps_) {                              \
            std::ostringstream cm_os_;                                         \
            cm_os_ << "Expected NEAR: " #actual " (" << cm_a_ << ") ~= "       \
                   << #expected " (" << cm_e_ << ") +/- " << cm_eps_;          \
            cmtest::fail(__FILE__, __LINE__, cm_os_.str());                    \
        }                                                                      \
    } while (0)
