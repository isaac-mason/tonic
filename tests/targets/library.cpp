#include "shared.hpp"

#include <cstdio>

namespace {

struct Announcer {
    Announcer() { std::fputs("library object constructed\n", stdout); }
    ~Announcer() { std::fputs("library object destroyed\n", stdout); }
};

Announcer announcer __attribute__((init_priority(101)));

struct Counter {
    int count = 0;
};

thread_local Counter counter;

}

LibraryError::LibraryError(const std::string &text, int number) : std::runtime_error(text), number(number) {}
LibraryError::~LibraryError() = default;

int library_fail_if_odd(int value) {
    if (value % 2 != 0) throw LibraryError("odd " + std::to_string(value), value);
    return value;
}

int library_call(int (*function)(int), int value) {
    struct Guard {
        int *count;
        ~Guard() { ++*count; }
    };
    Guard guard{&counter.count};
    return function(value);
}

int library_thread_count() { return counter.count; }
