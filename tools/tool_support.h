#pragma once

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace tool {

namespace fs = std::filesystem;

[[noreturn]] inline void fatal(const std::string &message) {
    std::fprintf(stderr, "error: %s\n", message.c_str());
    std::exit(1);
}

inline void warn(const std::string &message) {
    std::fprintf(stderr, "warning: %s\n", message.c_str());
}

inline bool read_file(const fs::path &path, std::string &out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    std::ostringstream buffer;
    buffer << in.rdbuf();
    out = buffer.str();
    return true;
}

inline void write_file(const fs::path &path, const std::string &data) {
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) fatal("unable to create '" + path.string() + "'");
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.close();
    if (!out) fatal("unable to write '" + path.string() + "'");
}

inline void write_output(const std::string &data) {
    if (std::fwrite(data.data(), 1, data.size(), stdout) != data.size() || std::fflush(stdout) != 0) fatal("unable to write the output");
}

inline bool copy_file_over(const fs::path &from, const fs::path &to) {
    std::error_code error;
    if (!fs::is_regular_file(from, error)) return false;
    fs::create_directories(to.parent_path(), error);
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, error);
    return !error;
}

inline std::vector<fs::path> list_files(const fs::path &root) {
    std::vector<fs::path> files;
    std::error_code error;
    for (fs::recursive_directory_iterator it(root, error), end; it != end; it.increment(error)) {
        if (error) fatal("unable to walk '" + root.string() + "'");
        if (it->is_regular_file()) files.push_back(fs::relative(it->path(), root));
    }
    std::sort(files.begin(), files.end());
    return files;
}

inline std::string trim(const std::string &text, const char *characters = " \r\n\t") {
    size_t begin = text.find_first_not_of(characters);
    if (begin == std::string::npos) return "";
    size_t end = text.find_last_not_of(characters);
    return text.substr(begin, end - begin + 1);
}

inline bool starts_with(const std::string &text, const std::string &prefix) {
    return text.compare(0, prefix.size(), prefix) == 0;
}

inline bool ends_with(const std::string &text, const std::string &suffix) {
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

}
