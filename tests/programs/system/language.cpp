#include <atomic>
#include <bit>
#include <concepts>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <new>
#include <type_traits>

extern "C" {
extern const unsigned char embedded_start[];
extern const unsigned char embedded_end[];
int replaceable();
int only_in_archive();
}

template <typename T>
concept Number = std::is_arithmetic_v<T>;

struct Options {
    int first = 1;
    int second = 2;
    const char *name = "none";
};

struct Counted {
    int value;
    static inline int alive = 0;
    explicit Counted(int start) : value(start) { alive++; }
    ~Counted() { alive--; }
};

static consteval int square(int value) { return value * value; }
static constinit std::atomic<int> shared{square(3)};
static thread_local constinit int local = 5;
static thread_local int zeroed[256];

template <Number T, T... Values>
static constexpr T total = (Values + ... + T{});

template <Number T>
static T sum(std::initializer_list<T> values) {
    T result{};
    for (T value : values) result += value;
    return result;
}

static double contracted(double a, double b, double c) { return a * b + c; }

int main() {
    Options options{.second = 7, .name = "designated"};
    if (options.first != 1 || options.second != 7) return 1;
    if (total<int, 1, 2, 3> != 6 || sum({1, 2, 3}) != 6) return 2;
    if (std::bit_cast<std::uint64_t>(1.0) != 0x3ff0000000000000u || std::popcount(0xffu) != 8) return 3;
    shared.fetch_add(1, std::memory_order_acq_rel);
    if (shared.load() != 10) return 4;
    local++;
    zeroed[255] = local;
    if (zeroed[255] != 6 || zeroed[0] != 0) return 5;

    alignas(Counted) unsigned char storage[sizeof(Counted)];
    Counted *counted = new (storage) Counted(4);
    if (counted->value != 4 || Counted::alive != 1) return 6;
    counted->~Counted();
    if (Counted::alive != 0) return 7;

    volatile double a = 1.0 + 0x1p-30;
    volatile double b = 1.0 - 0x1p-30;
    if (contracted(a, b, -1.0) != 0.0) return 8;

    volatile unsigned __int128 wide = static_cast<unsigned __int128>(1) << 100;
    if (static_cast<std::uint64_t>((wide / 3) >> 64) != 0x555555555) return 9;

    if (embedded_end - embedded_start != 9 || embedded_start[0] != 'e' || embedded_start[8] != '\n') return 10;
    if (replaceable() != 2 || only_in_archive() != 3) return 11;
    std::printf("language passed\n");
    return 0;
}
