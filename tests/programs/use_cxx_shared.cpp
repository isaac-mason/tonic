#include <iostream>

bool check_boundary();

int main() {
    if (!check_boundary()) return 1;
    std::cout << 42 << " ok\n";
}
