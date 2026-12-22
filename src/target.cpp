#include "target.h"

#include <stdlib.h>
#include <vector>

namespace {

std::vector<std::string> split(const std::string &text, char separator) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (true) {
        size_t position = text.find(separator, start);
        if (position == std::string::npos) {
            parts.push_back(text.substr(start));
            return parts;
        }
        parts.push_back(text.substr(start, position - start));
        start = position + 1;
    }
}

bool parseNumber(const std::string &text, unsigned &value) {
    if (text.empty() || text.find_first_not_of("0123456789") != std::string::npos) {
        return false;
    }
    value = static_cast<unsigned>(strtoul(text.c_str(), nullptr, 10));
    return true;
}

bool parseArch(const std::string &text, Arch &arch) {
    if (text == "x86_64") arch = Arch::X86_64;
    else if (text == "aarch64") arch = Arch::Aarch64;
    else if (text == "wasm32") arch = Arch::Wasm32;
    else if (text == "wasm64") arch = Arch::Wasm64;
    else return false;
    return true;
}

bool isHostArch(Arch arch) {
    return arch == Arch::X86_64 || arch == Arch::Aarch64;
}

bool parseGlibcVersion(const std::string &text, Version &version, std::string &error) {
    std::vector<std::string> parts = split(text, '.');
    if (parts.size() < 2 || parts.size() > 3) {
        error = "'" + text + "' is not a glibc version";
        return false;
    }
    unsigned numbers[3] = {0, 0, 0};
    for (size_t i = 0; i < parts.size(); i++) {
        if (!parseNumber(parts[i], numbers[i])) {
            error = "'" + text + "' is not a glibc version";
            return false;
        }
    }
    version = {numbers[0], numbers[1], numbers[2]};
    return true;
}

bool parseSemanticVersion(const std::string &text, Version &version) {
    std::vector<std::string> parts = split(text, '.');
    if (parts.size() < 2 || parts.size() > 3) {
        return false;
    }
    unsigned numbers[3] = {0, 0, 0};
    for (size_t i = 0; i < parts.size(); i++) {
        if (!parseNumber(parts[i], numbers[i])) {
            return false;
        }
    }
    version = {numbers[0], numbers[1], numbers[2]};
    return true;
}

bool parseVersionRange(const std::string &text, Version &minimum, Version &maximum, bool &hasMaximum) {
    size_t range = text.find("...");
    hasMaximum = range != std::string::npos;
    if (!parseSemanticVersion(text.substr(0, range), minimum)) {
        return false;
    }
    return !hasMaximum || parseSemanticVersion(text.substr(range + 3), maximum);
}

}

const char *archName(Arch arch) {
    switch (arch) {
    case Arch::X86_64: return "x86_64";
    case Arch::Aarch64: return "aarch64";
    case Arch::Wasm32: return "wasm32";
    case Arch::Wasm64: return "wasm64";
    }
    return "";
}

bool parseTarget(const std::string &name, Target &target, std::string &error) {
    std::vector<std::string> parts = split(name, '-');
    if (parts.size() < 2 || parts.size() > 3) {
        error = "target '" + name + "' is not <arch>-<os>[-<abi>]";
        return false;
    }
    Arch arch;
    if (!parseArch(parts[0], arch)) {
        error = "unsupported target '" + name + "'";
        return false;
    }
    std::string os = parts[1];
    std::string osVersion;
    size_t osDot = os.find('.');
    if (osDot != std::string::npos) {
        osVersion = os.substr(osDot + 1);
        os = os.substr(0, osDot);
    }
    std::string abi = parts.size() == 3 ? parts[2] : "";
    std::string abiName = abi;
    std::string abiVersion;
    size_t dot = abi.find('.');
    if (dot != std::string::npos) {
        abiName = abi.substr(0, dot);
        abiVersion = abi.substr(dot + 1);
    }

    if (!osVersion.empty() && os != "macos") {
        error = "target '" + name + "' has an operating system version, which tonic accepts only for macos";
        return false;
    }
    target.glibc = {0, 0, 0};
    target.isDarwin = false;
    target.hasOsVersion = !osVersion.empty();
    target.isWindows = false;
    const std::string arch_text = archName(arch);

    if (os == "linux" && isHostArch(arch)) {
        if (abiName.empty()) {
            abiName = "gnu";
        }
        target.os = Os::Linux;
        target.arch = arch;
        target.flavor = LinkerFlavor::Elf;
        if (abiName == "none" && abiVersion.empty()) {
            target.libc = Libc::None;
            target.clangTriple = arch_text + "-unknown-linux-unknown";
            target.name = arch_text + "-linux-none";
            return true;
        }
        if (abiName == "musl" && abiVersion.empty()) {
            target.libc = Libc::Musl;
            target.clangTriple = arch_text + "-unknown-linux-musl";
            target.name = arch_text + "-linux-musl";
            return true;
        }
        if (abiName == "gnu") {
            target.libc = Libc::Glibc;
            target.glibc = defaultGlibcVersion;
            if (!abiVersion.empty() && !parseGlibcVersion(abiVersion, target.glibc, error)) {
                return false;
            }
            target.clangTriple = arch_text + "-unknown-linux-gnu";
            target.name = arch_text + "-linux-gnu";
            return true;
        }
    }
    if (os == "macos" && isHostArch(arch) && (abi.empty() || abi == "none")) {
        Version minimum = defaultMacosVersion;
        if (!osVersion.empty()) {
            Version maximum = {0, 0, 0};
            bool hasMaximum = false;
            if (!parseVersionRange(osVersion, minimum, maximum, hasMaximum)) {
                error = "'" + osVersion + "' is not a macos version range";
                return false;
            }
        }
        target.os = Os::Macos;
        target.arch = arch;
        target.libc = Libc::Darwin;
        target.name = arch_text + "-macos";
        target.clangTriple = arch_text + "-apple-macos" + std::to_string(minimum.major) + "." + std::to_string(minimum.minor) + "." + std::to_string(minimum.patch);
        target.flavor = LinkerFlavor::MachO;
        target.isDarwin = true;
        return true;
    }
    if (os == "windows" && isHostArch(arch) && (abi.empty() || abi == "gnu")) {
        target.os = Os::Windows;
        target.arch = arch;
        target.libc = Libc::Mingw;
        target.name = arch_text + "-windows-gnu";
        target.clangTriple = arch_text + "-unknown-windows-gnu";
        target.flavor = LinkerFlavor::Coff;
        target.isWindows = true;
        return true;
    }
    if (os == "freestanding" && (arch == Arch::Wasm32 || arch == Arch::Wasm64) && (abi.empty() || abi == "none")) {
        target.os = Os::Freestanding;
        target.arch = arch;
        target.libc = Libc::None;
        target.name = arch_text + "-freestanding";
        target.clangTriple = arch_text + "-unknown-unknown";
        target.flavor = LinkerFlavor::Wasm;
        return true;
    }
    error = "unsupported target '" + name + "'";
    return false;
}
