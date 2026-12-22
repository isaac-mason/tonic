#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <new>

static int allocations;
static int releases;

void *operator new(std::size_t size) {
    ++allocations;
    if (void *block = std::malloc(size)) return block;
    throw std::bad_alloc();
}

void operator delete(void *block) noexcept {
    ++releases;
    std::free(block);
}

int main() {
    void *volatile block = ::operator new(1);
    ::operator delete(block);
    std::printf("own new %d, own delete %d\n", allocations, releases);
    return 0;
}
