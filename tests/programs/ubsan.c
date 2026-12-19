#include <limits.h>
#include <stdio.h>

int main(int argc, char **argv) {
    int value = INT_MAX - 1 + argc;
    fputs("before\n", stderr);
    value = value + 1;
    fputs("after\n", stderr);
    return value == 0;
}
