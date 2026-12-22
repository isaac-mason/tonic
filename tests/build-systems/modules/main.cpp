#include <cstdio>

import answer;

int main() {
    try {
        throw answer();
    } catch (int value) {
        std::printf("caught %d\n", value);
    }
}
