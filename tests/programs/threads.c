#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static long total;

static void *work(void *arg) {
    intptr_t id = (intptr_t)arg;
    for (int i = 0; i < 1000; i++) {
        pthread_mutex_lock(&lock);
        total += id;
        pthread_mutex_unlock(&lock);
    }
    return (void *)(id * 2);
}

int main(void) {
    pthread_t threads[4];
    long sum = 0;
    for (intptr_t i = 0; i < 4; i++) pthread_create(&threads[i], 0, work, (void *)(i + 1));
    for (int i = 0; i < 4; i++) {
        void *result;
        pthread_join(threads[i], &result);
        sum += (intptr_t)result;
    }
    char *text = malloc(32);
    strcpy(text, "threads");
    printf("%s total=%ld sum=%ld len=%zu\n", text, total, sum, strlen(text));
    free(text);
    return total == 10000 && sum == 20 ? 0 : 1;
}
