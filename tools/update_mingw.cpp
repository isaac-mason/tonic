#include "tool_support.h"

#include <cctype>
#include <map>
#include <set>

using namespace tool;

struct MergedLibrary {
    std::string name;
    std::vector<std::string> definition_names;
};

static const char *const kept_crt_files[] = {"COPYING", "include/config.h", "merged-import-libs.txt"};

static const char *const added_files[] = {
    "crt/mingw_dll_ctors_dtors.c",
    "crt/mingw_custom.c",
    "crt/crtdll_atexit_register.c",
    "crt/tlsdyn.c",
    "crt/tlsdtor.c",
    "crt/tlsthrd_register.c",
    "crt/tls_atexit_register.c",
    "crt/seh_signal_dispatcher.h",
    "include/thread_local.h",
    "libsrc/dxerr.def.h",
};

static const char *const definition_extensions[] = {".def", ".def.in"};

static const char *const definition_directories[] = {"lib32", "lib64", "libarm32", "libarm64", "lib-common", "def-include"};

static const char *const blacklisted_definitions[] = {
    "crtdll.def.in",
    "msvcp60.def",
    "msvcp110.def",
    "msvcp120_app.def.in",
    "msvcp120_clr0400.def",
    "msvcr40d.def.in",
    "msvcr70.def.in",
    "msvcr70d.def.in",
    "msvcr71.def.in",
    "msvcr71d.def.in",
    "msvcr80.def.in",
    "msvcr80d.def.in",
    "msvcr90.def.in",
    "msvcr90d.def.in",
    "msvcr100.def.in",
    "msvcr100d.def.in",
    "msvcr110.def.in",
    "msvcr110d.def.in",
    "msvcr120.def.in",
    "msvcr120d.def.in",
    "msvcr120_app.def.in",
    "msvcrt.def.in",
    "msvcrtd.def.in",
    "msvcrt10.def.in",
    "msvcrt20.def.in",
    "msvcrt40.def.in",
};

static const char *const skipped_mri_scripts[] = {
    "msvcr80.mri",
    "msvcr80d.mri",
    "msvcr90.mri",
    "msvcr90d.mri",
    "msvcr100.mri",
    "msvcr100d.mri",
    "msvcr110.mri",
    "msvcr110d.mri",
    "msvcr120.mri",
    "msvcr120d.mri",
    "msvcr120_app.mri",
    "msvcrt-os.mri",
    "ucrt.mri",
    "ucrtapp.mri",
    "onecore.mri",
    "windowsapp.mri",
};

static bool is_definition_directory(const std::string &name) {
    for (const char *directory : definition_directories)
        if (name == directory) return true;
    return false;
}

static bool equal_ignore_case(const std::string &a, const char *b) {
    size_t length = std::char_traits<char>::length(b);
    if (a.size() != length) return false;
    for (size_t i = 0; i < length; i++)
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) return false;
    return true;
}

static std::string library_name(const std::string &archive_name) {
    if (!starts_with(archive_name, "lib") || !ends_with(archive_name, ".a"))
        fatal("mri script creates lib with bad name: " + archive_name);
    std::string name = archive_name.substr(3, archive_name.size() - 5);
    if (name.empty() || name.find_first_of("/\\") != std::string::npos)
        fatal("mri script creates lib with bad name: " + archive_name);
    return name;
}

static std::vector<std::string> split_words(const std::string &line) {
    std::vector<std::string> words;
    std::istringstream stream(line);
    std::string word;
    while (stream >> word) words.push_back(word);
    return words;
}

static MergedLibrary parse_mri(const std::string &script_name, const std::string &script) {
    MergedLibrary library;
    bool created = false;
    std::istringstream lines(script);
    std::string raw;
    while (std::getline(lines, raw)) {
        std::string line = trim(raw, " \t\r");
        if (line.empty() || line[0] == ';' || line[0] == '*') continue;

        std::vector<std::string> words = split_words(line);
        const std::string &command = words[0];
        if (words.size() > 2) fatal("too many operands for '" + command + "' in " + script_name);

        if (equal_ignore_case(command, "CREATE")) {
            if (created) fatal("multiple 'CREATE' commands in " + script_name);
            if (words.size() < 2) fatal("missing operand for 'CREATE' command in " + script_name);
            library.name = library_name(words[1]);
            created = true;
        } else if (equal_ignore_case(command, "ADDLIB")) {
            if (!created) fatal("ADDLIB command before CREATE command in " + script_name);
            if (words.size() < 2) fatal("missing operand for 'ADDLIB' command in " + script_name);
            library.definition_names.push_back(library_name(words[1]));
        } else if (!equal_ignore_case(command, "SAVE") && !equal_ignore_case(command, "END")) {
            fatal("unknown command '" + command + "' in " + script_name);
        }
    }
    if (library.definition_names.empty()) fatal("mri script '" + script_name + "' added no libs");
    return library;
}

static void update_existing(const fs::path &destination, const fs::path &source, bool keep_winpthreads, bool &failed) {
    for (const fs::path &relative : list_files(destination)) {
        std::string path = relative.generic_string();
        if (copy_file_over(source / relative, destination / relative)) continue;

        std::error_code error;
        if (fs::exists(source / relative, error)) {
            std::fprintf(stderr, "error: unable to copy %s\n", path.c_str());
            failed = true;
            continue;
        }

        bool keep = false;
        if (keep_winpthreads) {
            for (const char *item : kept_crt_files)
                if (path == item) keep = true;
            if (starts_with(path, "winpthreads/")) keep = true;
        }
        if (!keep) {
            warn("deleting " + path);
            fs::remove(destination / relative, error);
        }
    }
}

static void visit_definitions(const fs::path &root, const fs::path &directory, const fs::path &destination,
                              std::set<std::string> &libraries_with_definitions, bool &failed) {
    std::vector<fs::directory_entry> entries;
    for (const fs::directory_entry &entry : fs::directory_iterator(directory)) entries.push_back(entry);
    std::sort(entries.begin(), entries.end());

    for (const fs::directory_entry &entry : entries) {
        fs::path relative = fs::relative(entry.path(), root);
        std::string basename = entry.path().filename().string();
        if (entry.is_directory()) {
            bool top_level = relative.parent_path().empty();
            if (top_level && !is_definition_directory(basename)) continue;
            visit_definitions(root, entry.path(), destination, libraries_with_definitions, failed);
            continue;
        }
        if (!entry.is_regular_file()) continue;

        std::string path = relative.generic_string();
        const char *extension = nullptr;
        for (const char *candidate : definition_extensions)
            if (ends_with(path, candidate)) {
                extension = candidate;
                break;
            }
        if (!extension) continue;

        bool blacklisted = false;
        for (const char *item : blacklisted_definitions)
            if (basename == item) blacklisted = true;
        if (blacklisted) continue;
        if (ends_with(basename, "_windowsapp.def")) continue;
        if (ends_with(basename, "_onecore.def")) continue;

        if (!copy_file_over(entry.path(), destination / relative)) {
            std::fprintf(stderr, "error: unable to copy %s\n", path.c_str());
            failed = true;
        }

        std::string directory_name = relative.parent_path().generic_string();
        if (directory_name.empty()) continue;
        if (is_definition_directory(directory_name) && directory_name != "def-include")
            libraries_with_definitions.insert(basename.substr(0, basename.size() - std::char_traits<char>::length(extension)));
    }
}

int main(int argc, char **argv) {
    if (argc != 3) {
        std::fprintf(stderr, "usage: update_mingw <tonic repository> <mingw-w64 source tree>\n");
        return 1;
    }

    fs::path destination_root = fs::path(argv[1]) / "lib/libc/mingw";
    fs::path source_crt = fs::path(argv[2]) / "mingw-w64-crt";

    if (!fs::is_directory(destination_root)) fatal("unable to open directory '" + destination_root.string() + "'");
    if (!fs::is_directory(source_crt)) fatal("unable to open directory '" + source_crt.string() + "'");

    bool failed = false;
    update_existing(destination_root, source_crt, true, failed);
    if (failed) return 1;

    for (const char *relative : added_files)
        if (!copy_file_over(source_crt / relative, destination_root / relative))
            fatal("unable to copy added file '" + std::string(relative) + "'");

    fs::path source_winpthreads = fs::path(argv[2]) / "mingw-w64-libraries/winpthreads/src";
    if (!fs::is_directory(source_winpthreads)) fatal("unable to open directory '" + source_winpthreads.string() + "'");
    update_existing(destination_root / "winpthreads", source_winpthreads, false, failed);
    if (failed) return 1;

    std::set<std::string> libraries_with_definitions;
    visit_definitions(source_crt, source_crt, destination_root, libraries_with_definitions, failed);
    if (failed) return 1;

    fs::path library_common = source_crt / "lib-common";
    if (!fs::is_directory(library_common)) fatal("unable to open directory '" + library_common.string() + "'");

    std::vector<MergedLibrary> merged_libraries;
    for (const fs::directory_entry &entry : fs::directory_iterator(library_common)) {
        std::string name = entry.path().filename().string();
        if (!entry.is_regular_file() || !ends_with(name, ".mri")) continue;

        bool skipped = false;
        for (const char *item : skipped_mri_scripts)
            if (name == item) skipped = true;
        if (skipped) continue;

        std::string script;
        if (!read_file(entry.path(), script)) fatal("unable to read " + entry.path().string());
        MergedLibrary merged = parse_mri(name, script);

        if (libraries_with_definitions.count(merged.name)) continue;
        for (const std::string &definition : merged.definition_names)
            if (!libraries_with_definitions.count(definition))
                fatal("unable to find def file '" + definition + ".def' for " + merged.name);
        merged_libraries.push_back(merged);
    }

    std::sort(merged_libraries.begin(), merged_libraries.end(),
              [](const MergedLibrary &a, const MergedLibrary &b) { return a.name < b.name; });

    std::string listing;
    for (const MergedLibrary &merged : merged_libraries) {
        listing += merged.name;
        for (const std::string &definition : merged.definition_names) listing += " " + definition;
        listing += "\n";
    }
    write_file(destination_root / "merged-import-libs.txt", listing);
    return 0;
}
