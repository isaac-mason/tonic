#include "tool_support.h"

#include <cstring>

using namespace tool;

static const char *const exempt_files[] = {
    "abilists",
    "symbol-changes",
    "README.md",
    "include/libc-modules.h",
    "include/config.h",
    "csu/abi-tag.h",
    "csu/abi-note.S",
    "stdlib/at_quick_exit.c",
    "stdlib/atexit.c",
    "sysdeps/pthread/pthread_atfork.c",
};

static const char *const added_files[] = {
    "COPYING.LIB",
    "LICENSES",
    "sysdeps/x86_64/x86-lp_size.h",
    "sysdeps/x86_64/x32/x86-lp_size.h",
};

static const char *const exempt_extensions[] = {
    "-2.33.S",
    "-2.33.c",
    "-2.32.c",
};

static bool is_exempt_file(const std::string &path) {
    for (const char *file : exempt_files)
        if (path == file) return true;
    return false;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: update_glibc <glibc source tree> <tonic repository>\n");
        return 1;
    }

    fs::path glibc_source = argv[1];
    fs::path destination = fs::path(argv[2]) / "lib/libc/glibc";
    fs::path generic_glibc = fs::path(argv[2]) / "lib/libc/include/generic-glibc";

    if (!fs::is_directory(destination)) fatal("unable to open destination directory '" + destination.string() + "'");
    if (!fs::is_directory(glibc_source)) fatal("unable to open '" + glibc_source.string() + "'");

    for (const fs::path &relative : list_files(destination)) {
        std::string path = relative.generic_string();
        if (relative.filename().string()[0] == '.') continue;
        if (is_exempt_file(path)) continue;
        bool extension_exempt = false;
        for (const char *extension : exempt_extensions)
            if (ends_with(path, extension)) extension_exempt = true;
        if (extension_exempt) continue;

        if (!copy_file_over(glibc_source / relative, destination / relative)) {
            // Deleted upstream files must disappear from the seeded tree.
            // A failed read or copy must never leave a stale file in place.
            std::error_code error;
            if (fs::exists(glibc_source / relative, error) || error)
                fatal("unable to copy '" + (glibc_source / relative).string() + "' to '" + (destination / relative).string() + "'");
            if (!fs::remove(destination / relative, error))
                fatal("unable to remove '" + (destination / relative).string() + "'");
            warn("deleting " + path);
        }
    }

    for (const char *relative : added_files) {
        if (!copy_file_over(glibc_source / relative, destination / relative))
            fatal("unable to copy added file '" + std::string(relative) + "'");
    }

    for (const fs::path &relative : list_files(destination / "include")) {
        std::string path = relative.generic_string();
        if (relative.filename().string()[0] == '.') continue;
        if (is_exempt_file(path)) continue;

        std::string generic_contents;
        if (!read_file(generic_glibc / relative, generic_contents)) continue;
        std::string include_contents;
        if (!read_file(destination / "include" / relative, include_contents))
            fatal("unable to load '" + (destination / "include" / relative).string() + "'");

        if (trim(generic_contents) == trim(include_contents))
            warn("same contents: '" + (generic_glibc / relative).string() + "' and '" +
                 (destination / "include" / relative).string() + "'");
    }
    return 0;
}
