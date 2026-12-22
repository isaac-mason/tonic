#include <cstdio>
#include <vector>

int main(int argc, char **) {
    std::vector<int> values(3);
    values.reserve(16);
    volatile int index = argc + 2;
    volatile int value = values[index];
    (void)value;
    std::puts("unchecked");
    return 0;
}
