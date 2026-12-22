#include <sanitizer/lsan_interface.h>
#include <stdio.h>
#include <stdlib.h>

void *volatile block;

int main(void) {
    block = malloc(1234);
    block = NULL;
    puts("ran");
    return 0;
}
