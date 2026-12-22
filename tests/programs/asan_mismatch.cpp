#include <cstdio>
#include <cstdlib>

int main() {
    int *volatile block = new int(1);
    std::free(block);
    std::puts("after");
    return 0;
}
