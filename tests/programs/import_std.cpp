import std;
import std.compat;

int main() {
    std::vector<int> numbers{3, 1, 2};
    std::ranges::sort(numbers);
    std::println("{} {}", numbers, ::strlen("four"));
    return 0;
}
