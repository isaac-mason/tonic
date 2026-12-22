#include "failure.h"

#include <stdexcept>

static void check(int value) {
    if (value == 42) throw std::runtime_error("caught " + std::to_string(value));
}

std::string failure(int value) {
    try {
        check(value);
    } catch (const std::exception &error) {
        return error.what();
    }
    return "missed";
}
