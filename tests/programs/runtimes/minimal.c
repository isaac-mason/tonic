#include <limits.h>
#include <stdio.h>

int main(int argc, char **argv) {
    volatile int value = INT_MAX;
    value = value + argc;
    puts("ran");
    return 0;
}
