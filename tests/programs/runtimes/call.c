#include <stdio.h>

static void greet(void) {
    puts("called");
}

int main(void) {
    void (*volatile call)(void) = greet;
    call();
    return 0;
}
