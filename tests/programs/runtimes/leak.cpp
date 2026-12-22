#include <cstdio>

int *volatile block;

int main() {
    block = new int[1234];
    block = nullptr;
    std::puts("ran");
}
