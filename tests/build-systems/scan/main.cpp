#include <cstdio>

int main() {
    try {
        throw 42;
    } catch (int value) {
        std::printf("caught %d\n", value);
    }
}
