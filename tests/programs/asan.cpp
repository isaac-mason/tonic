#include <cstdio>

int main(int argc, char **) {
    int *values = new int[4];
    delete[] values;
    std::printf("before\n");
    std::fflush(stdout);
    values[argc] = 1;
    std::printf("after\n");
    return 0;
}
