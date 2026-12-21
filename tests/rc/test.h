#pragma once

#include <cstdio>
#include <vector>

struct TestCase {
    const char *name;
    void (*fn)();
};

inline std::vector<TestCase> &testRegistry() {
    static std::vector<TestCase> registry;
    return registry;
}

inline bool &testFailed() {
    static bool failed = false;
    return failed;
}

struct TestRegistrar {
    TestRegistrar(const char *name, void (*fn)()) {
        testRegistry().push_back({name, fn});
    }
};

#define TEST_CONCAT2(a, b) a##b
#define TEST_CONCAT(a, b) TEST_CONCAT2(a, b)
#define TEST(name)                                                          \
    static void TEST_CONCAT(test_fn_, __LINE__)();                          \
    static TestRegistrar TEST_CONCAT(test_reg_, __LINE__)(                  \
        name, TEST_CONCAT(test_fn_, __LINE__));                             \
    static void TEST_CONCAT(test_fn_, __LINE__)()

#define EXPECT_EQ(expected, actual)                                         \
    do {                                                                    \
        auto &&_expected = (expected);                                      \
        auto &&_actual = (actual);                                          \
        if (!(_expected == _actual)) {                                      \
            std::fprintf(stderr, "FAIL %s:%d: %s == %s\n",                  \
                __FILE__, __LINE__, #expected, #actual);                    \
            testFailed() = true;                                            \
        }                                                                   \
    } while (0)

#if defined(__GNUC__) || defined(__clang__)
__attribute__((weak))
#endif
int main() {
    int passed = 0;
    int total = 0;
    for (const TestCase &test : testRegistry()) {
        total += 1;
        testFailed() = false;
        test.fn();
        if (testFailed()) {
            std::fprintf(stderr, "FAILED %s\n", test.name);
        } else {
            passed += 1;
        }
    }
    std::printf("passed %d/%d\n", passed, total);
    return passed == total ? 0 : 1;
}
