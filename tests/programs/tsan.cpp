#include <cstdio>
#include <thread>

static int counter;

int main() {
    std::thread first([] { for (int index = 0; index < 1000; index++) counter++; });
    std::thread second([] { for (int index = 0; index < 1000; index++) counter++; });
    first.join();
    second.join();
    std::printf("done\n");
    return 0;
}
