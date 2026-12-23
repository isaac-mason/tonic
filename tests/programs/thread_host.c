#include "thread_exit.h"
#include <dlfcn.h>
#include <stdio.h>

int main(int argc, char **argv) {
    if (argc != 2) return 2;
#ifdef LOAD_PLUGIN
    void *library = dlopen("./plugin.so", RTLD_NOW | RTLD_LOCAL);
    if (!library) {
        puts(dlerror());
        return 3;
    }
    void *(*worker)(void *) = dlsym(library, "worker");
    if (!worker) return 4;
#endif
    struct State state = {argv[1][0] == 'c', 0};
    pthread_t thread;
    void *result;
    if (pthread_create(&thread, NULL, worker, &state)) return 5;
    if (state.cancel && pthread_cancel(thread)) return 6;
    if (pthread_join(thread, &result)) return 7;
    if (result != (state.cancel ? PTHREAD_CANCELED : (void *)&state)) return 8;
    return state.cleanups == 1 ? 0 : 9;
}
