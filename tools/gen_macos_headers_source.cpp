#include "tool_support.h"

using namespace tool;

static void find_headers(const fs::path &directory, const std::string &prefix, std::vector<std::string> &paths) {
    std::vector<fs::directory_entry> entries;
    for (const fs::directory_entry &entry : fs::directory_iterator(directory)) entries.push_back(entry);
    std::sort(entries.begin(), entries.end());

    for (const fs::directory_entry &entry : entries) {
        std::string name = entry.path().filename().string();
        std::string path = prefix.empty() ? name : prefix + "/" + name;
        if (entry.is_symlink()) {
            if (entry.path().extension() == ".h") paths.push_back(path);
        } else if (entry.is_directory()) {
            find_headers(entry.path(), path, paths);
        } else if (entry.is_regular_file() && entry.path().extension() == ".h") {
            paths.push_back(path);
        }
    }
}

int main(int argc, char **argv) {
    std::vector<std::string> positionals;
    for (int i = 1; i < argc; i++) {
        std::string argument = argv[i];
        if (argument == "--help" || argument == "-h") {
            std::fprintf(stderr, "gen_macos_headers_source [dir]\n\nGeneral Options:\n-h, --help                    Print this help and exit\n");
            return 0;
        }
        positionals.push_back(argument);
    }
    if (positionals.size() != 1) fatal("expected one positional argument: [dir]");

    std::vector<std::string> paths;
    find_headers(positionals[0], "", paths);
    std::sort(paths.begin(), paths.end());

    std::string output = "#define _XOPEN_SOURCE\n";
    for (const std::string &path : paths) output += "#include <" + path + ">\n";
    output += "int main(int argc, char **argv) {\n    return 0;\n}";
    std::fwrite(output.data(), 1, output.size(), stdout);
    return 0;
}
