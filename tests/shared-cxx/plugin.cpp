#include <pthread.h>
#include <stdexcept>
#include <unistd.h>

struct Guard {
    int *count;
    ~Guard() { ++*count; }
};

extern "C" int raising() {
    int count = 0;
    try {
        Guard guard{&count};
        throw std::runtime_error("test");
    } catch (const std::runtime_error &) {
        return count;
    }
    return 0;
}

extern "C" void *leaving(void *arg) {
    Guard guard{static_cast<int *>(arg)};
    pthread_exit(arg);
}

extern "C" void *waiting(void *arg) {
    Guard guard{static_cast<int *>(arg)};
    for (;;) {
        pthread_testcancel();
        usleep(1000);
    }
}
