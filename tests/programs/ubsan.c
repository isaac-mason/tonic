#include <limits.h>
#include <stdio.h>

int main(int argc, char **argv) {
    int value = INT_MAX - 1 + argc;
    puts("before");
    value = value + 1;
    puts("after");
    return value == 0;
}
