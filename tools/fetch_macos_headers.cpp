#include "tool_support.h"

#include <cstring>

using namespace tool;

struct Architecture {
    const char *name;
    const char *compiler_name;
};

static const Architecture architectures[] = {
    {"aarch64", "arm64"},
    {"x86_64", "x86_64"},
};

static const char *const usage =
    "fetch_macos_headers [options] [cc args]\n"
    "\n"
    "Options:\n"
    "  --sysroot     Path to macOS SDK\n"
    "\n"
    "General Options:\n"
    "-h, --help                    Print this help and exit\n";

static std::string run_capture(const std::string &command) {
    FILE *pipe = popen(command.c_str(), "r");
    if (!pipe) fatal("unable to run '" + command + "'");
    std::string output;
    char buffer[4096];
    size_t count;
    while ((count = fread(buffer, 1, sizeof buffer, pipe)) > 0) output.append(buffer, count);
    pclose(pipe);
    return output;
}

static std::string quote(const std::string &text) {
    std::string quoted = "'";
    for (char c : text) {
        if (c == '\'') quoted += "'\\''";
        else quoted.push_back(c);
    }
    quoted += "'";
    return quoted;
}

static bool parse_version(const std::string &raw, unsigned &major, unsigned &minor) {
    unsigned parts[3] = {0, 0, 0};
    size_t count = 0;
    std::istringstream stream(raw);
    std::string part;
    while (std::getline(stream, part, '.')) {
        if (count >= 3 || part.empty() || part.find_first_not_of("0123456789") != std::string::npos) return false;
        parts[count++] = static_cast<unsigned>(std::stoul(part));
    }
    if (count == 0 || parts[1] > 255 || parts[2] > 255) return false;
    major = parts[0];
    minor = parts[1];
    return true;
}

static std::string deployment_target(const std::string &settings) {
    size_t key = settings.find("\"MACOSX_DEPLOYMENT_TARGET\"");
    if (key == std::string::npos) fatal("SDKSettings.json has no MACOSX_DEPLOYMENT_TARGET");
    size_t colon = settings.find(':', key);
    size_t open = settings.find('"', colon);
    size_t close = settings.find('"', open + 1);
    if (colon == std::string::npos || open == std::string::npos || close == std::string::npos)
        fatal("unable to read MACOSX_DEPLOYMENT_TARGET from SDKSettings.json");
    return settings.substr(open + 1, close - open - 1);
}

static void fetch_target(const std::vector<std::string> &extra_arguments, const std::string &sysroot,
                         const Architecture &architecture, unsigned major, unsigned minor) {
    const std::string depfile = "macos-headers.o.d";
    fs::path temporary = fs::absolute(".");

    std::string command = "cc -arch " + std::string(architecture.compiler_name) + " -mmacosx-version-min=" +
                          std::to_string(major) + "." + std::to_string(minor) + " -isysroot " + quote(sysroot) +
                          " -iwithsysroot /usr/include -o " + quote((temporary / "macos-headers").string()) +
                          " macos-headers.c -MD -MV -MF " + quote((temporary / depfile).string());
    for (const std::string &argument : extra_arguments) command += " " + quote(argument);
    if (std::system(command.c_str()) != 0) fatal("the C compiler failed: " + command);

    std::string list;
    if (!read_file(temporary / depfile, list)) fatal("unable to read " + depfile);

    fs::path headers = "headers";
    if (!fs::is_directory(headers))
        fatal("path 'headers' not found or not a directory. Did you accidentally delete it?");

    fs::path destination =
        headers / (std::string(architecture.name) + "-macos." + std::to_string(major) + "-none");
    std::error_code error;
    fs::remove_all(destination, error);
    fs::create_directories(destination);

    const std::string prefix = "/usr/include";
    std::istringstream lines(list);
    std::string line;
    while (std::getline(lines, line)) {
        if (line.find("clang") != std::string::npos) continue;
        size_t index = line.rfind(prefix);
        if (index == std::string::npos) continue;

        std::string relative = trim(line.substr(index + prefix.size() + 1), " \\\"");
        std::string source = trim(line, " \\\"");
        copy_file_over(source, destination / relative);
        if (!fs::is_regular_file(destination / relative)) fatal("unable to copy '" + source + "'");
    }
}

int main(int argc, char **argv) {
    std::vector<std::string> extra_arguments;
    std::string sysroot;

    for (int i = 1; i < argc; i++) {
        std::string argument = argv[i];
        if (argument == "--help" || argument == "-h") {
            std::fputs(usage, stderr);
            return 0;
        } else if (argument == "--sysroot") {
            if (i + 1 >= argc) fatal("expected parameter after '--sysroot'");
            sysroot = argv[++i];
        } else {
            extra_arguments.push_back(argument);
        }
    }

    if (sysroot.empty()) {
        sysroot = trim(run_capture("xcrun --sdk macosx --show-sdk-path 2>/dev/null"));
        if (sysroot.empty()) fatal("no SDK found; you can provide one explicitly with '--sysroot' flag");
    }

    std::string settings;
    if (!read_file(fs::path(sysroot) / "SDKSettings.json", settings))
        fatal("unable to read '" + sysroot + "/SDKSettings.json'");

    std::string target = deployment_target(settings);
    unsigned major = 0, minor = 0;
    if (!parse_version(target, major, minor)) fatal("don't know how to parse SDK version: " + target);
    std::fprintf(stderr, "found SDK deployment target macOS %u.%u\n", major, minor);

    for (const Architecture &architecture : architectures)
        fetch_target(extra_arguments, sysroot, architecture, major, minor);
    return 0;
}
