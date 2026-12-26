#include "registered.hpp"
#include "shared.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <numeric>
#include <thread>
#include <unwind.h>
#include <vector>

static int faults;

static void check(bool held, const char *what) {
    if (!held) {
        std::printf("fault: %s\n", what);
        faults++;
    }
}

namespace {

struct Announcer {
    Announcer() { std::fputs("program object constructed\n", stdout); }
    ~Announcer() { std::fputs("program object destroyed\n", stdout); }
};

Announcer announcer __attribute__((init_priority(102)));

std::atomic<int> exits;

struct ExitNote {
    int touched = 0;
    ~ExitNote() { exits += touched; }
};

thread_local ExitNote exit_note;

_Unwind_Reason_Code count_frame(struct _Unwind_Context *, void *frames) {
    return ++*static_cast<int *>(frames) < 1000 ? _URC_NO_REASON : _URC_NORMAL_STOP;
}

int throw_in_program(int value) {
    if (value > 2) throw std::out_of_range("over " + std::to_string(value));
    return value * 2;
}

}

int main() {
    int caught = 0;
    for (int value = 0; value < 6; value++) {
        try {
            check(library_fail_if_odd(value) == value, "library result");
        } catch (const LibraryError &error) {
            check(error.number == value && error.what()[0] == 'o', "the error of the library");
            caught++;
        }
    }
    check(caught == 3, "exceptions of the library");

    int passed = 0;
    for (int value = 0; value < 5; value++) {
        try {
            check(library_call(throw_in_program, value) == value * 2, "call through the library");
        } catch (const std::out_of_range &) {
            passed++;
        }
    }
    check(passed == 2, "exceptions through the library");
    check(library_thread_count() == 5, "destructors during unwinding in the library");

#ifdef CAN_REGISTER_FRAMES
    check(with_registered_copy([](int (*copy)(int (*)(int), int)) {
        if (copy(library_fail_if_odd, 2) != 3) return false;
        try {
            copy(library_fail_if_odd, 1);
        } catch (const LibraryError &error) {
            return error.number == 1;
        }
        return false;
    }), "exceptions of the library through a registered frame");
    const char *registered = "caught";
#else
    const char *registered = "skipped";
#endif

    int frames = 0;
#if defined(__arm__) && defined(__GLIBC__)
    // libgcc_s ends an EHABI backtrace this way, at the frame that cannot be unwound.
    const _Unwind_Reason_Code end = _URC_FAILURE;
#else
    const _Unwind_Reason_Code end = _URC_END_OF_STACK;
#endif
    check(_Unwind_Backtrace(count_frame, &frames) == end && frames > 0, "the stack does not end");

    std::vector<int> sums(4);
    std::vector<std::thread> threads;
    std::mutex lock;
    int thrown = 0;
    for (int index = 0; index < 4; index++) {
        threads.emplace_back([&, index] {
            exit_note.touched = 1;
            for (int step = 0; step < 1000; step++) sums[index] += step % 3;
            try {
                library_fail_if_odd(1);
            } catch (const std::runtime_error &) {
                std::lock_guard<std::mutex> held(lock);
                thrown++;
            }
            library_call([](int value) { return value; }, 0);
            check(library_thread_count() == 1, "thread-local of the library is shared");
        });
    }
    for (std::thread &thread : threads) thread.join();
    check(thrown == 4, "exceptions in threads");
    check(exits == 4, "destructors of thread-locals");
    check(std::accumulate(sums.begin(), sums.end(), 0) == 3996, "thread sums");

    auto owned = std::make_unique<std::string>("text");
    long double root = std::sqrt(static_cast<long double>(owned->size()));
    char text[64];
    std::snprintf(text, sizeof text, "%.4Lf", root);
    check(std::string(text) == "2.0000", "long double in C++");

    std::printf("cxx caught=%d through=%d registered=%s threads=%d sum=%d root=%s\n", caught, passed, registered, thrown,
                std::accumulate(sums.begin(), sums.end(), 0), text);
    return faults != 0;
}
