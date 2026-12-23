#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

int main(int argc, char **argv) {
    char *copy = malloc(32);
    if (!copy || !argv[0]) return 2;
    strcpy(copy, "hello from C");
    printf("%s %.3f %d\n", copy, sqrt((double)argc * 2), time(NULL) > 0);
    free(copy);
    return 0;
}
