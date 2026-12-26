#include "../targets/registered.hpp"
#include "boundary.h"

#include <cstring>
#include <memory>
#include <thread>

static bool check(const char *name) {
    auto is = [name](const char *expected) { return std::strcmp(name, expected) == 0; };
    if (is("derived") || is("standard")) {
        try {
            raise_error(is("derived") ? 0 : 1);
        } catch (const std::runtime_error &error) {
            return is(error.what());
        }
    } else if (is("number")) {
        try {
            raise_error(2);
        } catch (int n) {
            return n == 42;
        }
    } else if (is("text")) {
        try {
            raise_error(3);
        } catch (const char *text) {
            return is(text);
        }
    } else if (is("reverse")) {
        return catch_callback([] { throw std::out_of_range("reverse"); });
    } else if (is("type")) {
        return error_type() == typeid(std::runtime_error);
    } else if (is("cast")) {
        std::unique_ptr<std::exception> error(make_error());
        return dynamic_cast<std::runtime_error *>(error.get()) != nullptr;
    } else if (is("rethrow") || is("current") || is("uncaught")) {
        try {
            raise_error(0);
        } catch (...) {
            if (is("current")) return capture() != nullptr;
            if (is("rethrow")) return rethrow_error();
        }
        return pending() == 0 && std::uncaught_exceptions() == 0;
    } else if (is("category")) {
        return library_code() == std::errc::invalid_argument;
    } else if (is("output")) {
        if (stream() != &std::cout) return false;
        std::cout << 42 << ' ';
        return true;
    } else if (is("thread")) {
        std::exception_ptr error;
        std::thread worker([&] {
            try {
                raise_error(1);
            } catch (...) {
                error = capture();
            }
        });
        worker.join();
        if (!error) return false;
        try {
            std::rethrow_exception(error);
        } catch (const std::runtime_error &e) {
            return std::strcmp(e.what(), "standard") == 0;
        }
    } else if (is("tls")) {
        int count = 0;
        std::thread worker(register_cleanup, &count);
        worker.join();
        return count == 1;
    } else if (is("registered")) {
#ifdef CAN_REGISTER_FRAMES
        return with_registered_copy([](int (*copy)(int (*)(int), int)) {
            auto raise = [](int kind) {
                raise_error(kind);
                return 0;
            };
            try {
                copy(raise, 1);
            } catch (const std::runtime_error &error) {
                return std::strcmp(error.what(), "standard") == 0;
            }
            return false;
        });
#endif
    } else if (is("locale")) {
        struct Punctuation : std::numpunct<char> {
            char do_decimal_point() const override { return '!'; }
        };
        std::locale custom(std::locale::classic(), new Punctuation);
        auto saved = std::locale::global(custom);
        auto observed = current_locale();
        std::locale::global(saved);
        return observed == custom && std::use_facet<std::numpunct<char>>(observed).decimal_point() == '!';
    }
    return false;
}

int main(int argc, char **argv) {
#ifndef CAN_REGISTER_FRAMES
    if (argc == 2 && std::strcmp(argv[1], "registered") == 0) {
        std::cout << "registered skipped\n";
        return 0;
    }
#endif
    if (argc != 2 || !check(argv[1])) return 1;
    std::cout << argv[1] << " ok\n";
}
