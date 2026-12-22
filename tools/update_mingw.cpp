#include "tool_support.h"

#include <cctype>
#include <map>
#include <set>

using namespace tool;

struct MergedLibrary {
    std::string name;
    std::vector<std::string> definition_names;
};

struct Machine {
    const char *list_name;
    const char *directory;
};

static const Machine machines[] = {
    {"mingw-x86_64-sources.txt", "lib64"},
    {"mingw-aarch64-sources.txt", "libarm64"},
};

static const char *const leading_archives[] = {"mingw32", "mingwex", "mingwthrd", "ucrt_extra", "kernel32"};

static const char *const excluded_archives[] = {
    "delayimp",
    "gmon",
    "moldname",
    "msvcr100_extra",
    "msvcr110_extra",
    "msvcr120_app_extra",
    "msvcr120_extra",
    "msvcr80_extra",
    "msvcr90_extra",
    "msvcrt_common",
    "msvcrt_extra",
    "scrnsave",
    "scrnsavw",
    "ucrtapp_extra",
};

static const char *const startup_sources[] = {"crt/crtexe.c", "crt/crtdll.c"};

static const std::map<std::string, bool> makefile_conditions = {
    {"ARM64EC", false},
    {"ARM64X", false},
    {"DELAY_IMPORT_LIBS", false},
    {"DLLTOOL_HAS_TEMP_PREFIX", false},
    {"ENABLE_DFP", false},
    {"LIB32", false},
    {"LIB64", true},
    {"LIBARM32", false},
    {"LIBARM64", true},
    {"MSVC", false},
    {"W32API", false},
    {"WITHSYSROOT", false},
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

struct Copy {
    fs::path from;
    fs::path to;
};

static void add_copy(std::vector<Copy> &copies, const fs::path &from, const fs::path &to) {
    std::error_code error;
    if (!fs::is_regular_file(from, error) || !std::ifstream(from, std::ios::binary)) fatal("unable to read " + from.string());
    copies.push_back({from, to});
}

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

struct Makefile {
    std::map<std::string, std::string> variables;

    std::vector<std::string> expand(const std::string &name, int depth = 0) const {
        if (depth > 16) fatal("variable '" + name + "' expands too deeply");
        auto found = variables.find(name);
        if (found == variables.end()) fatal("undefined makefile variable '" + name + "'");
        std::vector<std::string> words;
        for (const std::string &word : split_words(found->second)) {
            if (starts_with(word, "$(") && ends_with(word, ")")) {
                std::vector<std::string> nested = expand(word.substr(2, word.size() - 3), depth + 1);
                words.insert(words.end(), nested.begin(), nested.end());
            } else {
                words.push_back(word);
            }
        }
        return words;
    }
};

static Makefile parse_makefile(const fs::path &path) {
    std::string text;
    if (!read_file(path, text)) fatal("unable to read " + path.string());
    Makefile makefile;
    std::vector<bool> active;
    auto enabled = [&] { return std::find(active.begin(), active.end(), false) == active.end(); };
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        std::string part;
        while (ends_with(line = trim(line, "\r"), "\\") && std::getline(lines, part)) line = line.substr(0, line.size() - 1) + " " + part;
        if (line.empty() || line[0] == '\t' || line[0] == '#') continue;

        std::vector<std::string> words = split_words(line);
        if (words.empty()) continue;
        if (words[0] == "if") {
            if (words.size() != 2) fatal("malformed conditional '" + line + "' in " + path.string());
            bool negated = words[1][0] == '!';
            auto condition = makefile_conditions.find(words[1].substr(negated ? 1 : 0));
            if (condition == makefile_conditions.end()) fatal("unknown conditional '" + line + "' in " + path.string());
            active.push_back(condition->second != negated);
            continue;
        }
        if (words[0] == "else" || words[0] == "endif") {
            if (active.empty()) fatal("unmatched '" + words[0] + "' in " + path.string());
            if (words[0] == "else")
                active.back() = !active.back();
            else
                active.pop_back();
            continue;
        }
        if (!enabled()) continue;

        size_t equals = line.find('=');
        if (equals == std::string::npos || equals == 0) continue;
        bool append = line[equals - 1] == '+';
        std::string name = trim(line.substr(0, append ? equals - 1 : equals));
        if (name.empty() || name.find_first_of(" \t:") != std::string::npos) continue;
        std::string value = line.substr(equals + 1);
        if (append)
            makefile.variables[name] += " " + value;
        else
            makefile.variables[name] = value;
    }
    if (!active.empty()) fatal("unterminated conditional in " + path.string());
    return makefile;
}

static bool is_source(const std::string &path) {
    return ends_with(path, ".c") || ends_with(path, ".S") || ends_with(path, ".s");
}

static void append_sources(const std::vector<std::string> &words, std::vector<std::string> &sources, std::set<std::string> &seen) {
    for (const std::string &word : words)
        if (is_source(word) && seen.insert(word).second) sources.push_back(word);
}

static std::set<std::string> machine_archives(const Makefile &makefile, const std::string &prefix, const std::string &suffix) {
    std::set<std::string> archives;
    for (const auto &variable : makefile.variables)
        if (starts_with(variable.first, prefix) && ends_with(variable.first, suffix))
            archives.insert(variable.first.substr(prefix.size(), variable.first.size() - prefix.size() - suffix.size()));
    for (const char *archive : excluded_archives) archives.erase(archive);
    return archives;
}

static std::vector<std::string> machine_sources(const Makefile &makefile, const std::string &directory) {
    std::string prefix = directory + "_lib";
    std::string suffix = "_a_SOURCES";
    std::set<std::string> archives = machine_archives(makefile, prefix, suffix);

    std::vector<std::string> sources;
    std::set<std::string> seen;
    for (const char *archive : leading_archives) {
        if (!archives.erase(archive)) fatal("no sources for lib" + std::string(archive) + ".a in " + directory);
        append_sources(makefile.expand(prefix + archive + suffix), sources, seen);
    }
    for (const std::string &archive : archives) append_sources(makefile.expand(prefix + archive + suffix), sources, seen);
    for (const Machine &machine : machines) {
        std::string other = std::string(machine.directory) + "_lib";
        for (const std::string &archive : machine_archives(makefile, other, suffix)) {
            std::vector<std::string> shared;
            for (const std::string &word : makefile.expand(other + archive + suffix))
                if (starts_with(word, "libsrc/")) shared.push_back(word);
            append_sources(shared, sources, seen);
        }
    }
    return sources;
}

static std::vector<std::string> quoted_includes(const std::string &text) {
    std::vector<std::string> names;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        line = trim(line);
        if (line.empty() || line[0] != '#') continue;
        line = trim(line.substr(1));
        if (!starts_with(line, "include")) continue;
        line = trim(line.substr(7));
        if (line.size() < 2 || (line[0] != '"' && line[0] != '<')) continue;
        size_t end = line.find(line[0] == '"' ? '"' : '>', 1);
        if (end != std::string::npos) names.push_back(line.substr(1, end - 1));
    }
    return names;
}

static void add_with_includes(const fs::path &root, const fs::path &include, const std::string &relative, std::set<std::string> &files) {
    std::string path = fs::path(relative).lexically_normal().generic_string();
    if (!files.insert(path).second) return;
    std::string text;
    if (!read_file(root / path, text)) fatal("unable to read " + (root / path).string());
    for (const std::string &name : quoted_includes(text)) {
        for (const fs::path &base : {fs::path(path).parent_path(), include}) {
            fs::path candidate = (base / name).lexically_normal();
            std::error_code error;
            if (starts_with(candidate.generic_string(), "..") || !fs::is_regular_file(root / candidate, error)) continue;
            add_with_includes(root, include, candidate.generic_string(), files);
            break;
        }
    }
}

static void remove_directories(const fs::path &root) {
    std::vector<fs::path> directories;
    for (const fs::directory_entry &entry : fs::directory_iterator(root)) {
        if (entry.is_directory()) directories.push_back(entry.path());
    }
    for (const fs::path &directory : directories) fs::remove_all(directory);
}

static void check_config(const fs::path &input, const std::string &config) {
    std::string text;
    if (!read_file(input, text)) fatal("unable to read " + input.string());
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        std::vector<std::string> words = split_words(line);
        if (words.size() != 2 || words[0] != "#undef") continue;
        std::set<std::string> names;
        for (const std::string &word : split_words(config)) names.insert(word);
        if (!names.count(words[1])) fatal("include/config.h does not settle " + words[1]);
    }
}

static std::vector<fs::path> matching_headers(const fs::path &configured, const fs::path &source, const std::string &name) {
    std::error_code error;
    std::vector<fs::path> headers;
    for (const fs::path &root : {configured, source}) {
        fs::path path = root / name;
        std::string pattern = path.filename().string();
        size_t star = pattern.find('*');
        if (star == std::string::npos) {
            if (fs::is_regular_file(path, error)) headers.push_back(path);
        } else if (fs::is_directory(path.parent_path(), error)) {
            for (const fs::directory_entry &entry : fs::directory_iterator(path.parent_path())) {
                std::string candidate = entry.path().filename().string();
                if (candidate.size() + 1 >= pattern.size() && starts_with(candidate, pattern.substr(0, star)) &&
                    ends_with(candidate, pattern.substr(star + 1)))
                    headers.push_back(entry.path());
            }
        }
        if (!headers.empty()) return headers;
    }
    fatal("header '" + name + "' does not exist");
}

static void collect_headers(const fs::path &source_root, const fs::path &configured, const fs::path &destination,
                            std::vector<Copy> &copies) {
    Makefile makefile = parse_makefile(configured / "Makefile");
    size_t count = 0;
    for (const auto &variable : makefile.variables) {
        if (!ends_with(variable.first, "head_HEADERS")) continue;
        std::string directory_variable = variable.first.substr(0, variable.first.size() - 8) + "dir";
        auto directory = makefile.variables.find(directory_variable);
        if (directory == makefile.variables.end()) fatal("undefined makefile variable '" + directory_variable + "'");
        std::string relative = trim(directory->second);
        std::string base = "$(baseheaddir)";
        if (variable.first == "basehead_HEADERS")
            relative = "";
        else if (starts_with(relative, base))
            relative = trim(relative.substr(base.size()), "/");
        else
            fatal("unexpected header directory '" + relative + "'");
        for (const std::string &name : makefile.expand(variable.first)) {
            for (const fs::path &header : matching_headers(configured, source_root / "mingw-w64-headers", name))
                add_copy(copies, header, destination / relative / header.filename());
            count++;
        }
    }
    if (count == 0) fatal("the configured Makefile installs no headers");

    fs::path winpthreads = source_root / "mingw-w64-libraries/winpthreads";
    for (const std::string &name : parse_makefile(winpthreads / "Makefile.am").expand("include_HEADERS"))
        add_copy(copies, winpthreads / name, destination / fs::path(name).filename());
}

static void visit_definitions(const fs::path &root, const fs::path &directory, const fs::path &destination,
                              std::set<std::string> &libraries_with_definitions, std::vector<Copy> &copies) {
    std::vector<fs::directory_entry> entries;
    for (const fs::directory_entry &entry : fs::directory_iterator(directory)) entries.push_back(entry);
    std::sort(entries.begin(), entries.end());

    for (const fs::directory_entry &entry : entries) {
        fs::path relative = fs::relative(entry.path(), root);
        std::string basename = entry.path().filename().string();
        if (entry.is_directory()) {
            bool top_level = relative.parent_path().empty();
            if (top_level && !is_definition_directory(basename)) continue;
            visit_definitions(root, entry.path(), destination, libraries_with_definitions, copies);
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

        add_copy(copies, entry.path(), destination / relative);

        std::string directory_name = relative.parent_path().generic_string();
        if (directory_name.empty()) continue;
        if (is_definition_directory(directory_name) && directory_name != "def-include")
            libraries_with_definitions.insert(basename.substr(0, basename.size() - std::char_traits<char>::length(extension)));
    }
}

int main(int argc, char **argv) {
    if (argc != 4) {
        std::fprintf(stderr, "usage: update_mingw <tonic repository> <mingw-w64 source tree> <configured mingw-w64-headers>\n");
        return 1;
    }

    fs::path repository = argv[1];
    fs::path source_root = argv[2];
    fs::path destination_root = repository / "lib/libc/mingw";
    fs::path source_crt = source_root / "mingw-w64-crt";
    fs::path source_winpthreads = source_root / "mingw-w64-libraries/winpthreads";

    if (!fs::is_directory(destination_root)) fatal("unable to open directory '" + destination_root.string() + "'");
    if (!fs::is_directory(source_crt)) fatal("unable to open directory '" + source_crt.string() + "'");

    fs::path headers = repository / "lib/libc/include/any-windows-any";
    std::vector<Copy> copies;
    std::map<fs::path, std::string> lists;
    collect_headers(source_root, argv[3], headers, copies);

    std::string config;
    if (!read_file(destination_root / "include/config.h", config)) fatal("unable to read include/config.h");
    check_config(source_crt / "config.h.in", config);

    Makefile makefile = parse_makefile(source_crt / "Makefile.am");
    std::set<std::string> crt_files;
    for (const char *source : startup_sources) add_with_includes(source_crt, "include", source, crt_files);
    for (const Machine &machine : machines) {
        std::string list;
        for (const std::string &source : machine_sources(makefile, machine.directory)) {
            add_with_includes(source_crt, "include", source, crt_files);
            list += source + "\n";
        }
        lists[repository / "tools/pieces" / machine.list_name] = list;
    }

    std::set<std::string> winpthreads_files;
    std::string winpthreads_list;
    for (const std::string &source : parse_makefile(source_winpthreads / "Makefile.am").expand("libwinpthread_la_SOURCES")) {
        if (!is_source(source)) continue;
        if (!starts_with(source, "src/")) fatal("unexpected winpthreads source '" + source + "'");
        std::string name = source.substr(4);
        add_with_includes(source_winpthreads / "src", "", name, winpthreads_files);
        winpthreads_list += "winpthreads/" + name + "\n";
    }
    lists[repository / "tools/pieces/mingw-winpthreads-sources.txt"] = winpthreads_list;

    for (const char *file : {"COPYING", "DISCLAIMER", "DISCLAIMER.PD"})
        add_copy(copies, source_root / file, destination_root / file);
    add_copy(copies, source_root / "COPYING.MinGW-w64-runtime/COPYING.MinGW-w64-runtime.txt",
             destination_root / "COPYING.MinGW-w64-runtime.txt");
    for (const std::string &file : crt_files) add_copy(copies, source_crt / file, destination_root / file);
    for (const std::string &file : winpthreads_files)
        add_copy(copies, source_winpthreads / "src" / file, destination_root / "winpthreads" / file);

    std::set<std::string> libraries_with_definitions;
    visit_definitions(source_crt, source_crt, destination_root, libraries_with_definitions, copies);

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
    lists[destination_root / "merged-import-libs.txt"] = listing;
    lists[destination_root / "include/config.h"] = config;

    fs::remove_all(headers);
    remove_directories(destination_root);
    for (const Copy &copy : copies)
        if (!copy_file_over(copy.from, copy.to)) fatal("unable to copy " + copy.from.string());
    for (const auto &[path, text] : lists) write_file(path, text);
    return 0;
}
