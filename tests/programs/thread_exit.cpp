#include "thread_exit.h"

struct Guard {
    State *state;
    ~Guard() { ++state->cleanups; }
};

void *worker(void *data) {
    Guard guard{static_cast<State *>(data)};
    if (!guard.state->cancel) pthread_exit(data);
    for (;;) pthread_testcancel();
}
