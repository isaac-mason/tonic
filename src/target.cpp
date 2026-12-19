#include "target.h"

#include <vector>

namespace {

std::vector<std::string> split(const std::string &text) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t dash = text.find('-', start);
        if (dash == std::string::npos) {
            parts.push_back(text.substr(start));
            return parts;
        }
        parts.push_back(text.substr(start, dash - start));
        start = dash + 1;
    }
}

bool isArch(const std::string &arch) {
    return arch == "x86_64" || arch == "aarch64";
}

}

bool parseTarget(const std::string &name, Target &target, std::string &error) {
    std::vector<std::string> parts = split(name);
    if (parts.size() < 2 || parts.size() > 3) {
        error = "target '" + name + "' is not <arch>-<os>[-<abi>]";
        return false;
    }
    const std::string &arch = parts[0];
    const std::string &os = parts[1];
    std::string abi = parts.size() == 3 ? parts[2] : "";
    target.isDarwin = false;
    target.isWindows = false;
    if (os == "linux" && isArch(arch) && (abi.empty() || abi == "none")) {
        target.clangTriple = arch + "-unknown-linux-unknown";
        target.flavor = LinkerFlavor::Elf;
        return true;
    }
    if (os == "macos" && isArch(arch) && (abi.empty() || abi == "none")) {
        target.clangTriple = arch + "-apple-macos11.0.0";
        target.flavor = LinkerFlavor::MachO;
        target.isDarwin = true;
        return true;
    }
    if (os == "windows" && isArch(arch) && (abi.empty() || abi == "gnu")) {
        target.clangTriple = arch + "-unknown-windows-gnu";
        target.flavor = LinkerFlavor::Coff;
        target.isWindows = true;
        return true;
    }
    if (os == "freestanding" && (arch == "wasm32" || arch == "wasm64") && (abi.empty() || abi == "none")) {
        target.clangTriple = arch + "-unknown-unknown";
        target.flavor = LinkerFlavor::Wasm;
        return true;
    }
    error = "unsupported target '" + name + "'";
    return false;
}
