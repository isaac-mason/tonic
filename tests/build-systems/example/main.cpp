#include <iostream>
#include <stdexcept>
#include <thread>

extern "C" int digits(const char *);

int main() {
    int count = 0;
    std::thread worker([&] { count = digits("a12b3"); });
    worker.join();
    try {
        if (count > 2)
            throw std::range_error("too many digits");
    } catch (const std::range_error &e) {
        std::cout << e.what() << ": " << count << '\n';
        return count != 3;
    }
    return 1;
}
