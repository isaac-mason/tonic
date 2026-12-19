#include <pthread.h>
#include <stdio.h>

static int counter;

static void *work(void *argument) {
    (void)argument;
    for (int index = 0; index < 1000; index++) {
        counter++;
    }
    return 0;
}

int main(void) {
    pthread_t first;
    pthread_t second;
    pthread_create(&first, 0, work, 0);
    pthread_create(&second, 0, work, 0);
    pthread_join(first, 0);
    pthread_join(second, 0);
    printf("done\n");
    return 0;
}
