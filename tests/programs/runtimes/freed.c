#include <stdio.h>
#include <stdlib.h>

void *volatile block;

int main(void) {
    block = malloc(1234);
    free(block);
    puts("ran");
    return 0;
}
