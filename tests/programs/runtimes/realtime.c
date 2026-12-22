#include <stdio.h>
#include <stdlib.h>

void *volatile block;

void process(void) __attribute__((nonblocking)) {
    block = malloc(16);
}

int main(void) {
    process();
    puts("ran");
    return 0;
}
