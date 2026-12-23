#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>

int main() {
    for (int index = 0; index < 200; index++) {
        std::once_flag flag;
        int value = 0;
        auto shared = std::make_shared<int>(index);
        auto read = [&, shared] {
            std::call_once(flag, [&] { value = *shared; });
            if (value != index)
                std::puts("wrong");
        };
        std::thread first(read);
        std::thread second(read);
        first.join();
        second.join();
    }
    std::puts("done");
}
