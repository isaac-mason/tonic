#include "tool_support.h"

using namespace tool;

static const char *const usage =
    "fetch_macos_headers --include <SDK>/usr/include --frameworks <SDK>/System/Library/Frameworks --out <directory>\n"
    "                    <depfile>...\n"
    "\n"
    "Copies every header below the SDK's usr/include that a dependency file lists (the -MD -MV output of preprocessing\n"
    "macos-headers.c with that directory as the only system include path and the frameworks directory as the only\n"
    "framework path) into the output directory, keeping the path below usr/include; a framework's header becomes\n"
    "<Name>/<header>. The files of several dependency files, one per architecture, are united; a file whose contents\n"
    "differ between them is an error.\n"
    "\n"
    "General Options:\n"
    "-h, --help                    Print this help and exit\n";

static std::vector<std::string> listed_files(const std::string &depfile) {
    std::string text;
    if (!read_file(depfile, text)) fatal("unable to read '" + depfile + "'");
    std::vector<std::string> files;
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        size_t colon = line.find(": ");
        if (colon != std::string::npos && line.find('/') > colon) line = line.substr(colon + 1);
        std::string path = trim(line, " \\\"\r");
        if (!path.empty()) files.push_back(path);
    }
    return files;
}

static fs::path framework_header(const fs::path &relative) {
    std::vector<std::string> parts;
    for (const fs::path &part : relative) parts.push_back(part.generic_string());
    if (parts.size() < 3 || parts[0] == ".." || !ends_with(parts[0], ".framework") || parts[1] != "Headers") return {};
    fs::path result = parts[0].substr(0, parts[0].size() - std::string(".framework").size());
    for (size_t i = 2; i < parts.size(); i++) result /= parts[i];
    return result;
}

int main(int argc, char **argv) {
    std::string include, frameworks, out;
    std::vector<std::string> depfiles;
    for (int i = 1; i < argc; i++) {
        std::string argument = argv[i];
        if (argument == "--help" || argument == "-h") {
            std::fputs(usage, stderr);
            return 0;
        } else if (argument == "--include") {
            if (i + 1 >= argc) fatal("expected parameter after '--include'");
            include = argv[++i];
        } else if (argument == "--frameworks") {
            if (i + 1 >= argc) fatal("expected parameter after '--frameworks'");
            frameworks = argv[++i];
        } else if (argument == "--out") {
            if (i + 1 >= argc) fatal("expected parameter after '--out'");
            out = argv[++i];
        } else {
            depfiles.push_back(argument);
        }
    }
    if (include.empty() || frameworks.empty() || out.empty() || depfiles.empty())
        fatal("expected --include, --frameworks, --out and a dependency file");

    const fs::path root = fs::path(include).lexically_normal();
    const fs::path framework_root = fs::path(frameworks).lexically_normal();
    for (const std::string &depfile : depfiles) {
        for (const std::string &file : listed_files(depfile)) {
            fs::path source = fs::path(file).lexically_normal();
            fs::path relative = source.lexically_relative(root);
            if (relative.empty() || *relative.begin() == "..") {
                relative = framework_header(source.lexically_relative(framework_root));
                if (relative.empty()) continue;
            }

            fs::path destination = fs::path(out) / relative;
            std::string existing, contents;
            if (!read_file(source, contents)) fatal("unable to read '" + source.string() + "'");
            if (read_file(destination, existing)) {
                if (existing != contents) fatal("'" + relative.generic_string() + "' differs between architectures");
                continue;
            }
            write_file(destination, contents);
        }
    }
    return 0;
}
