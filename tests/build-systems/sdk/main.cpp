#include <CoreFoundation/CoreFoundation.h>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <zlib.h>

int main() {
    try {
        if (zlibVersion()[0] == '1' && !std::isinf(1.0)) throw std::length_error("three");
    } catch (const std::length_error &) {
        std::printf("caught %ld\n", 39 + static_cast<long>(CFStringGetLength(CFSTR("abc"))));
    }
}
