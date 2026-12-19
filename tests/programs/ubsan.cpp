#include <cstdio>

struct Base {
    virtual ~Base() {}
};

struct Derived : Base {
    int member = 1;
};

int main() {
    Base base;
    std::fputs("before\n", stderr);
    Derived *derived = static_cast<Derived *>(&base);
    int value = derived->member;
    std::fputs("after\n", stderr);
    return value == 0;
}
