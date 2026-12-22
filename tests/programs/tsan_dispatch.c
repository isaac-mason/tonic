#include <dispatch/dispatch.h>
#include <stdio.h>

static long value;

static void add(void *context) {
    (void)context;
    for (int i = 0; i < 1000; i++) value++;
}

int main(void) {
    dispatch_queue_t queue = dispatch_queue_create("tonic", NULL);
    for (int i = 0; i < 50; i++) dispatch_async_f(queue, NULL, add);
    dispatch_sync_f(queue, NULL, add);
    printf("%ld\n", value);
    return value != 51000;
}
