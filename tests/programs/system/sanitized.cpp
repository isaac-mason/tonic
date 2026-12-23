#include <cstdio>
#include <cstdlib>
#include <cstring>

int main(int count, char **arguments) {
    const char *mistake = count > 1 ? arguments[1] : "none";
    volatile int number = 0x7fffffff;
    int *volatile block = static_cast<int *>(std::malloc(sizeof(int)));
    *block = 1;
    if (!std::strcmp(mistake, "overflow")) number = number + *block;
    std::free(block);
    if (!std::strcmp(mistake, "freed")) number = *block;
    std::printf("after\n");
    return 0;
}
