#include <iostream>
#include <string>
#include <thread>
extern "C" int shout(int);
std::string greet(const std::string &);
int main() {
    int value = 0;
    std::thread([&] { value = shout(21); }).join();
    std::cout << greet("cmake") << ' ' << value << std::endl;
    return value == 42 ? 0 : 1;
}
