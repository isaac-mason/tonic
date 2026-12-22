#include <profile/instr_prof_interface.h>
#include <stdio.h>

static int classify(int value) {
    if (value > 1) return 1;
    return 0;
}

int main(int argc, char **argv) {
    printf("profiled %d\n", classify(argc));
    return 0;
}
