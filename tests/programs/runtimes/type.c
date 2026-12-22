#include <stdio.h>
#include <stdlib.h>

int main(void) {
    int *integer = malloc(sizeof(int));
    float *volatile real = (float *)integer;
    *integer = 1;
    *real = 2.0f;
    puts("ran");
    return *integer == 1;
}
