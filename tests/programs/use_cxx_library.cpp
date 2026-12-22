#include <iostream>
#include <stdexcept>
#include <string>

int count_odd(int limit);

int main() {
    int caught = count_odd(6);
    try {
        throw std::runtime_error("program");
    } catch (const std::exception &error) {
        std::cout << error.what() << " caught=" << caught + 1 << std::endl;
    }
    return 0;
}
