#ifdef __ANDROID__
#include <cctype>
#endif

import std;
import std.compat;

int main() {
#ifdef __ANDROID__
    if (!std::isdigit('4') || !::isalpha('a')) return 1;
#endif
    std::vector<int> numbers{3, 1, 2};
    std::ranges::sort(numbers);
    std::println("{} {}", numbers, ::strlen("four"));
    return 0;
}
