#include "test.h"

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
