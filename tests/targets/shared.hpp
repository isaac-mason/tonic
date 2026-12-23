#include <stdexcept>
#include <string>

struct __attribute__((visibility("default"))) LibraryError : std::runtime_error {
    explicit LibraryError(const std::string &text, int number);
    ~LibraryError() override;
    int number;
};

int library_fail_if_odd(int value);
int library_call(int (*function)(int), int value);
int library_thread_count();
