#include "boundary.h"

struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

void raise_error(int kind) {
    switch (kind) {
    case 0: throw Error("derived");
    case 1: throw std::runtime_error("standard");
    case 2: throw 42;
    default: throw "text";
    }
}

bool catch_callback(void (*callback)()) {
    try {
        callback();
    } catch (const std::logic_error &) {
        return true;
    }
    return false;
}

const std::type_info &error_type() { return typeid(std::runtime_error); }
std::exception *make_error() { return new Error("cast"); }

bool rethrow_error() {
    try {
        throw;
    } catch (const std::runtime_error &) {
        return true;
    } catch (...) {
        return false;
    }
}

std::exception_ptr capture() { return std::current_exception(); }
int pending() { return std::uncaught_exceptions(); }
std::error_code library_code() { return std::make_error_code(std::errc::invalid_argument); }
std::ostream *stream() {
    std::cout << "library " << std::hex;
    return &std::cout;
}

void register_cleanup(int *count) {
    struct Cleanup {
        int *count;
        ~Cleanup() { ++*count; }
    };
    thread_local Cleanup cleanup{count};
    (void)cleanup;
}

std::locale current_locale() { return std::locale(); }

void raise_for_c() { raise_error(1); }

int catch_for_c(void (*function)()) {
    try {
        function();
    } catch (const std::runtime_error &) {
        return 1;
    }
    return 0;
}
