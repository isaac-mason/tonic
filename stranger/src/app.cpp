#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

struct Base { virtual ~Base() = default; };
struct Derived : Base { int value = 7; };
thread_local int counter = 0;

int main() {
    std::vector<std::thread> threads;
    std::mutex mutex;
    int total = 0;
    for (int i = 0; i < 4; i++)
        threads.emplace_back([&, i] { counter += i; std::lock_guard<std::mutex> lock(mutex); total += counter; });
    for (auto &thread : threads) thread.join();
    std::unique_ptr<Base> base = std::make_unique<Derived>();
    std::string caught = "nothing";
    try { std::vector<int>().at(3); } catch (const std::out_of_range &) { caught = "out_of_range"; }
    try { std::stoi("x"); } catch (const std::exception &) { caught += "+exception"; }
    std::ostringstream text;
    text << "hello from C++ " << total << ' ' << caught << ' ' << dynamic_cast<Derived *>(base.get())->value << ' '
         << std::filesystem::exists(std::filesystem::current_path()) << ' '
         << std::regex_match("abc123", std::regex("[a-z]+[0-9]+"));
    std::cout << text.str() << std::endl;
    return total == 6 ? 0 : 1;
}
