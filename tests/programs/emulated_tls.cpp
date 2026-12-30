#include <cstdio>
#include <string>
#include <thread>

extern thread_local std::string name;
extern thread_local int count;
int bump();

#ifdef LIBRARY
thread_local std::string name = "first";
thread_local int count = 5;
int bump() { name += "!"; return ++count; }
#else
int main() {
    bump();
    int other = 0;
    std::string seen;
    std::thread([&] { bump(); other = bump(); seen = name; }).join();
    std::printf("%s %d %s %d\n", name.c_str(), count, seen.c_str(), other);
}
#endif
