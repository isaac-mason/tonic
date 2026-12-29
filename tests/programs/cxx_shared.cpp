#include "../shared-cxx/boundary.h"

#include <filesystem>
#include <memory>
#include <string>
#include <thread>

bool check_boundary() {
    int count = 0;
    std::thread worker(register_cleanup, &count);
    worker.join();
    std::unique_ptr<std::exception> error(make_error());
    if (count != 1 || !dynamic_cast<std::runtime_error *>(error.get())) return false;
    if (error_type() != typeid(std::runtime_error) || stream() != &std::cout) return false;
    if (!catch_callback([] { throw std::out_of_range("reverse"); })) return false;
    try {
        raise_error(0);
    } catch (const std::runtime_error &caught) {
        return std::filesystem::current_path().is_absolute() && std::string(caught.what()) == "derived";
    }
    return false;
}
