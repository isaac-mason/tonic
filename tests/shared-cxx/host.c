#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *load(const char *name, int flags) {
    void *handle = dlopen(name, RTLD_NOW | flags);
    if (!handle) {
        puts(dlerror());
        exit(2);
    }
    return handle;
}

int main(int argc, char **argv) {
    if (argc != 6) return 2;
    int flags = strcmp(argv[1], "global") == 0 ? RTLD_GLOBAL : RTLD_LOCAL;
    load(argv[2], flags);
    load(argv[3], flags);
    void *handle = load(argv[4], flags);
    void *symbol = dlsym(handle, argv[5]);
    if (!symbol) return 3;
    if (strcmp(argv[5], "raising") == 0) {
        int (*raise_error)(void) = symbol;
        return raise_error() != 1;
    }
    void *(*worker)(void *) = symbol;
    pthread_t thread;
    int count = 0;
    void *result;
    if (pthread_create(&thread, NULL, worker, &count)) return 4;
    int cancel = strcmp(argv[5], "waiting") == 0;
    if (cancel && pthread_cancel(thread)) return 5;
    if (pthread_join(thread, &result)) return 6;
    return count != 1 || result != (cancel ? PTHREAD_CANCELED : (void *)&count);
}
