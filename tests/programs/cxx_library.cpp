#include <iostream>
#include <stdexcept>
#include <string>

struct LibraryError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

static int fail_if_odd(int value) {
    if (value % 2 != 0) throw LibraryError("odd " + std::to_string(value));
    return 0;
}

int count_odd(int limit) {
    int caught = 0;
    for (int value = 0; value < limit; value++) {
        try {
            fail_if_odd(value);
        } catch (const std::runtime_error &error) {
            caught += error.what()[0] == 'o';
        }
    }
    std::cout << "library caught=" << caught << std::endl;
    return caught;
}
