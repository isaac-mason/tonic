#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    int *values = malloc(4 * sizeof(int));
    free(values);
    printf("before\n");
    fflush(stdout);
    values[argc] = 1;
    printf("after\n");
    return 0;
}
