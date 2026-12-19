#include <algorithm>
#include <cstdio>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

struct Shape {
    virtual ~Shape() = default;
    virtual int sides() const = 0;
};

struct Triangle : Shape {
    int sides() const override { return 3; }
};

struct Square : Shape {
    int sides() const override { return 4; }
};

static int fail_if_odd(int value) {
    if (value % 2 != 0) {
        throw std::runtime_error("odd " + std::to_string(value));
    }
    return value;
}

int main() {
    std::vector<std::unique_ptr<Shape>> shapes;
    shapes.push_back(std::make_unique<Triangle>());
    shapes.push_back(std::make_unique<Square>());
    int total = 0;
    for (const auto &shape : shapes) {
        total += shape->sides();
    }

    std::map<std::string, int> counts;
    for (const char *word : {"a", "b", "a", "c", "a"}) {
        counts[word]++;
    }

    int caught = 0;
    for (int value = 0; value < 6; value++) {
        try {
            fail_if_odd(value);
        } catch (const std::runtime_error &error) {
            caught += error.what()[0] == 'o';
        }
    }

    int sums[4] = {0, 0, 0, 0};
    std::vector<std::thread> threads;
    for (int index = 0; index < 4; index++) {
        threads.emplace_back([&sums, index] {
            for (int step = 0; step < 1000; step++) {
                sums[index] += step % 3;
            }
        });
    }
    for (std::thread &thread : threads) {
        thread.join();
    }
    std::sort(std::begin(sums), std::end(sums));

    std::printf("cxx shapes=%d a=%d caught=%d sum=%d\n", total, counts["a"], caught, sums[0] + sums[3]);
    return 0;
}
