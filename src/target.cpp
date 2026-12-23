#include "target.h"

#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/VersionTuple.h"
#include "llvm/TargetParser/Triple.h"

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
    if (text == "x86_64" || text == "amd64") arch = Arch::X86_64;
    else if (text == "aarch64" || text == "arm64") arch = Arch::Aarch64;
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
    if (parts.size() > 3) {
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
    if (!parseSemanticVersion(text.substr(0, range), minimum) || minimum.major == 0) {
        return false;
    }
    return !hasMaximum || parseSemanticVersion(text.substr(range + 3), maximum);
}

bool parseWindowsVersion(llvm::StringRef text, unsigned &version) {
    unsigned full = 0;
    version = llvm::StringSwitch<unsigned>(text)
                  .Case("nt4", 0x0400)
                  .Case("win2k", 0x0500)
                  .Case("xp", 0x0501)
                  .Case("ws2003", 0x0502)
                  .Case("vista", 0x0600)
                  .Case("win7", 0x0601)
                  .Case("win8", 0x0602)
                  .Case("win8_1", 0x0603)
                  .Cases({"win10", "win10_th2", "win10_rs1", "win10_rs2", "win10_rs3", "win10_rs4", "win10_rs5"}, 0x0A00)
                  .Cases({"win10_19h1", "win10_vb", "win10_mn", "win10_fe", "win10_co", "win10_ni", "win10_cu"}, 0x0A00)
                  .Cases({"win11_zn", "win11_ga", "win11_ge", "win11_dt", "win11_br", "win11_kr"}, 0x0A00)
                  .Default(0);
    if (version == 0 && !text.getAsInteger(0, full)) {
        version = full >> 16;
    }
    return version != 0;
}

bool fromTriple(const std::string &name, std::string &result, bool &usesDarwinVersion) {
    llvm::Triple triple(llvm::Triple::normalize(name));
    llvm::StringRef arch = triple.getArchName();
    llvm::StringRef environment = triple.getEnvironmentName();
    if (arch == "x86_64" || arch == "amd64") {
        result = "x86_64";
    } else if (arch == "aarch64" || arch == "arm64") {
        result = "aarch64";
    } else if (triple.isWasm()) {
        result = arch.str();
    } else {
        return false;
    }
    if (triple.isMacOSX()) {
        bool versioned = triple.getOSName().find_first_of(".0123456789") != llvm::StringRef::npos;
        llvm::VersionTuple version;
        if (!environment.empty() || versioned != (triple.getOSMajorVersion() != 0) || !triple.getMacOSXVersion(version)) {
            return false;
        }
        result += "-macos";
        if (versioned) {
            result += "." + std::to_string(version.getMajor()) + "." + std::to_string(version.getMinor().value_or(0)) + "." + std::to_string(version.getSubminor().value_or(0));
        }
        usesDarwinVersion = triple.getOS() == llvm::Triple::Darwin;
        return true;
    }
    if (triple.getOS() == llvm::Triple::Linux && triple.getOSName() == "linux") {
        result += "-linux";
        if (environment.empty() || environment == "musl" || environment == "none") {
            result += environment.empty() ? "" : "-" + environment.str();
            return true;
        }
        if (environment.consume_front("gnu") && (environment.empty() || environment.front() == '.')) {
            result += "-gnu" + environment.str();
            return true;
        }
        return false;
    }
    if (triple.isWindowsGNUEnvironment() && environment == "gnu" && !triple.getOSName().starts_with("windows.")) {
        result += "-windows-gnu";
        return true;
    }
    auto unnamed = [](llvm::StringRef part) { return part.empty() || part == "unknown" || part == "none"; };
    if (triple.isWasm() && unnamed(triple.getVendorName()) && unnamed(triple.getOSName()) && unnamed(environment)) {
        result += "-freestanding";
        return true;
    }
    return false;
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

static bool parseTonicTarget(const std::string &name, Target &target, std::string &error) {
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

    if (!osVersion.empty() && os != "macos" && os != "windows") {
        error = "target '" + name + "' has an operating system version, which tonic accepts only for macos and windows";
        return false;
    }
    target.glibc = {0, 0, 0};
    target.windowsVersion = defaultWindowsVersion;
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
        unsigned maximum;
        size_t range = osVersion.find("...");
        if (!osVersion.empty() && (!parseWindowsVersion(osVersion.substr(0, range), target.windowsVersion) ||
                                   (range != std::string::npos && !parseWindowsVersion(osVersion.substr(range + 3), maximum)))) {
            error = "'" + osVersion + "' is not a windows version range";
            return false;
        }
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

bool parseTarget(const std::string &name, Target &target, std::string &error) {
    target.usesDarwinVersion = false;
    if (parseTonicTarget(name, target, error)) {
        return true;
    }
    std::string converted;
    std::string ignored;
    bool usesDarwinVersion = false;
    if (!fromTriple(name, converted, usesDarwinVersion) || !parseTonicTarget(converted, target, ignored)) {
        return false;
    }
    target.usesDarwinVersion = usesDarwinVersion;
    target.hasOsVersion = target.hasOsVersion && !usesDarwinVersion;
    return true;
}
