#include <cstddef>
#include <cstdio>
#include <new>

int main() {
    volatile std::size_t size = std::size_t(1) << 50;
    try {
        char *volatile block = new char[size];
        delete[] block;
    } catch (const std::bad_alloc &) {
    }
    std::puts("after");
    return 0;
}
