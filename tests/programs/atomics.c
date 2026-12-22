#include <pthread.h>
#include <stdio.h>

struct Wide {
    long long parts[4];
};

static struct Wide wide;
static __int128 pair __attribute__((aligned(16)));
static int torn;

static void *work(void *argument) {
    (void)argument;
    for (int i = 0; i < 20000; i++) {
        struct Wide expected, desired;
        __atomic_load(&wide, &expected, __ATOMIC_SEQ_CST);
        do {
            for (int part = 1; part < 4; part++) {
                if (expected.parts[part] != expected.parts[0]) __atomic_store_n(&torn, 1, __ATOMIC_SEQ_CST);
            }
            for (int part = 0; part < 4; part++) desired.parts[part] = expected.parts[part] + 1;
        } while (!__atomic_compare_exchange(&wide, &expected, &desired, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST));
        __atomic_fetch_add(&pair, ((__int128)1 << 64) + 1, __ATOMIC_SEQ_CST);
    }
    return 0;
}

int main(void) {
    pthread_t threads[4];
    for (int i = 0; i < 4; i++) pthread_create(&threads[i], 0, work, 0);
    for (int i = 0; i < 4; i++) pthread_join(threads[i], 0);
    struct Wide last, next = {{7, 7, 7, 7}}, previous;
    __atomic_exchange(&wide, &next, &previous, __ATOMIC_SEQ_CST);
    __atomic_store(&wide, &previous, __ATOMIC_SEQ_CST);
    __atomic_load(&wide, &last, __ATOMIC_SEQ_CST);
    printf("atomics wide=%lld pair=%lld,%lld torn=%d\n", last.parts[3], (long long)(pair >> 64), (long long)pair, torn);
    return 0;
}
