#include "thread_exit.h"

static void cleanup(struct State **state) { ++(*state)->cleanups; }

void *worker(void *data) {
    struct State *state __attribute__((cleanup(cleanup))) = data;
    if (!state->cancel) pthread_exit(data);
    for (;;) pthread_testcancel();
}
