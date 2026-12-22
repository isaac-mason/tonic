#include <cstdio>

struct Base {
    virtual ~Base() {}
};

struct Derived : Base {
    int member = 1;
};

int main() {
    Base base;
    std::puts("before");
    Derived *derived = static_cast<Derived *>(&base);
    int value = derived->member;
    std::puts("after");
    return value == 0;
}
