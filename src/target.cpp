#include "target.h"

#include "target_names.h"

#include "llvm/ADT/StringRef.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/VersionTuple.h"
#include "llvm/TargetParser/Triple.h"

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
    return !llvm::StringRef(text).getAsInteger(10, value);
}

bool parseArch(const std::string &text, Arch &arch) {
    if (text == "amd64") {
        arch = Arch::X86_64;
        return true;
    }
    if (text == "arm64") {
        arch = Arch::Aarch64;
        return true;
    }
    if (text == "i386" || text == "i486" || text == "i586" || text == "i686") {
        arch = Arch::X86;
        return true;
    }
    if (text == "ppc64le") {
        arch = Arch::Powerpc64le;
        return true;
    }
    for (int i = 0; i <= static_cast<int>(Arch::Sparc64); i++) {
        if (text == archName(static_cast<Arch>(i))) {
            arch = static_cast<Arch>(i);
            return true;
        }
    }
    return false;
}

bool isHostArch(Arch arch) {
    return arch == Arch::X86_64 || arch == Arch::Aarch64;
}

bool isMips64Arch(Arch arch) {
    return arch == Arch::Mips64 || arch == Arch::Mips64el || arch == Arch::Mips64n8 || arch == Arch::Mips64n8el ||
           arch == Arch::Mips64r6 || arch == Arch::Mips64r6el;
}

Version startingGlibc(Arch arch, Abi abi) {
    switch (arch) {
    case Arch::Arm:
    case Arch::Armeb:
    case Arch::Mips:
    case Arch::Mipsel:
    case Arch::Mipsf32:
    case Arch::Mipsf32el:
    case Arch::Mipsf64:
    case Arch::Mipsf64el:
    case Arch::Mipsf64n8:
    case Arch::Mipsf64n8el:
    case Arch::Mipsn8:
    case Arch::Mipsn8el:
    case Arch::Mipsr6:
    case Arch::Mipsr6el:
    case Arch::Powerpc:
    case Arch::Sparc:
    case Arch::X86: return {2, 34, 0};
    case Arch::Powerpc64le: return {2, 32, 0};
    default: return isMips64Arch(arch) && (abi == Abi::Gnun32 || abi == Abi::Gnun32sf) ? Version{2, 34, 0} : defaultGlibcVersion;
    }
}

std::string canonicalAbi(Arch arch, const std::string &abi) {
    if (archFamily(arch) == ArchFamily::Arm) {
        if (abi == "gnueabihf") return "gnu";
        if (abi == "gnueabi") return "gnusf";
        if (abi == "musleabihf") return "musl";
        if (abi == "musleabi") return "muslsf";
    }
    if (isMips64Arch(arch)) {
        if (abi == "gnuabi64") return "gnu";
        if (abi == "gnuabin32") return "gnun32";
        if (abi == "muslabi64") return "musl";
        if (abi == "muslabin32") return "musln32";
    }
    return abi;
}

bool parseAbi(const std::string &text, Abi &abi) {
    for (int i = static_cast<int>(Abi::Gnu); i <= static_cast<int>(Abi::N32sf); i++) {
        if (text == abiName(static_cast<Abi>(i))) {
            abi = static_cast<Abi>(i);
            return true;
        }
    }
    return false;
}

bool isGlibcAbi(Abi abi) {
    return abi == Abi::Gnu || abi == Abi::Gnusf || abi == Abi::Gnun32 || abi == Abi::Gnun32sf || abi == Abi::Gnux32;
}

std::string llvmArchName(Arch arch) {
    switch (arch) {
    case Arch::X86: return "i386";
    case Arch::Aarch64be: return "aarch64_be";
    case Arch::Arm: return "armv7a";
    case Arch::Armeb: return "armebv7a";
    case Arch::Thumb: return "thumbv7a";
    case Arch::Thumbeb: return "thumbebv7a";
    case Arch::Mips:
    case Arch::Mipsf32:
    case Arch::Mipsf64:
    case Arch::Mipsf64n8:
    case Arch::Mipsn8: return "mips";
    case Arch::Mipsel:
    case Arch::Mipsf32el:
    case Arch::Mipsf64el:
    case Arch::Mipsf64n8el:
    case Arch::Mipsn8el: return "mipsel";
    case Arch::Mips64:
    case Arch::Mips64n8: return "mips64";
    case Arch::Mips64el:
    case Arch::Mips64n8el: return "mips64el";
    case Arch::Mipsr6: return "mipsisa32r6";
    case Arch::Mipsr6el: return "mipsisa32r6el";
    case Arch::Mips64r6: return "mipsisa64r6";
    case Arch::Mips64r6el: return "mipsisa64r6el";
    case Arch::X86_64:
    case Arch::Aarch64:
    case Arch::Wasm32:
    case Arch::Wasm64:
    case Arch::Hexagon:
    case Arch::Loongarch32:
    case Arch::Loongarch64:
    case Arch::Powerpc:
    case Arch::Powerpc64:
    case Arch::Powerpc64le:
    case Arch::Riscv32:
    case Arch::Riscv64:
    case Arch::S390x:
    case Arch::Sparc:
    case Arch::Sparc64: return archName(arch);
    }
    return "";
}

std::string llvmAbiName(Arch arch, Abi abi) {
    bool arm = archFamily(arch) == ArchFamily::Arm;
    switch (abi) {
    case Abi::None: return arm ? "eabihf" : "unknown";
    case Abi::Android: return "android";
    case Abi::Gnu: return arm ? "gnueabihf" : "gnu";
    case Abi::Gnusf: return arm ? "gnueabi" : "gnusf";
    case Abi::Gnun32:
    case Abi::Gnun32sf: return "gnuabin32";
    case Abi::Gnux32: return "gnux32";
    case Abi::Musl: return arm ? "musleabihf" : "musl";
    case Abi::Muslsf: return arm ? "musleabi" : "muslsf";
    case Abi::Muslf32: return "muslf32";
    case Abi::Musln32:
    case Abi::Musln32sf:
    case Abi::N32sf: return "muslabin32";
    case Abi::Muslx32: return "muslx32";
    case Abi::Sf: return arm ? "eabi" : "unknown";
    }
    return "";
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

bool parseTripleArch(llvm::StringRef name, Arch &arch) {
    if (name == "aarch64_be") arch = Arch::Aarch64be;
    else if (name == "armv7" || name == "armv7a" || name == "armv7l") arch = Arch::Arm;
    else if (name == "armebv7" || name == "armebv7a") arch = Arch::Armeb;
    else if (name == "thumbv7" || name == "thumbv7a") arch = Arch::Thumb;
    else if (name == "thumbebv7" || name == "thumbebv7a") arch = Arch::Thumbeb;
    else if (name == "mipsisa32r6") arch = Arch::Mipsr6;
    else if (name == "mipsisa32r6el") arch = Arch::Mipsr6el;
    else if (name == "mipsisa64r6") arch = Arch::Mips64r6;
    else if (name == "mipsisa64r6el") arch = Arch::Mips64r6el;
    else if (name == "ppc") arch = Arch::Powerpc;
    else if (name == "ppc64") arch = Arch::Powerpc64;
    else return parseArch(name.str(), arch);
    return true;
}

bool fromTriple(const std::string &name, std::string &result, bool &usesDarwinVersion) {
    llvm::Triple triple(llvm::Triple::normalize(name));
    llvm::StringRef arch = triple.getArchName();
    llvm::StringRef environment = triple.getEnvironmentName();
    Arch parsed;
    if (triple.isWasm()) {
        result = arch.str();
    } else if (parseTripleArch(arch, parsed)) {
        result = archName(parsed);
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
        if (!environment.empty()) {
            result += "-" + environment.str();
        }
        return true;
    }
    if (triple.isOSFreeBSD() || triple.isOSNetBSD() || triple.isOSOpenBSD()) {
        llvm::StringRef system = triple.isOSFreeBSD() ? "freebsd" : triple.isOSNetBSD() ? "netbsd" : "openbsd";
        llvm::StringRef version = triple.getOSName();
        if (!version.consume_front(system)) {
            return false;
        }
        result += "-" + system.str();
        if (!version.empty()) {
            result += "." + version.str();
        }
        if (!environment.empty() && environment != "unknown") {
            result += "-" + environment.str();
        }
        return true;
    }
    if (triple.isWindowsGNUEnvironment() && environment == "gnu" && !llvm::StringRef(name).contains("-windows.")) {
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
    case Arch::X86: return "x86";
    case Arch::Aarch64be: return "aarch64be";
    case Arch::Arm: return "arm";
    case Arch::Armeb: return "armeb";
    case Arch::Thumb: return "thumb";
    case Arch::Thumbeb: return "thumbeb";
    case Arch::Hexagon: return "hexagon";
    case Arch::Loongarch32: return "loongarch32";
    case Arch::Loongarch64: return "loongarch64";
    case Arch::Mips: return "mips";
    case Arch::Mipsel: return "mipsel";
    case Arch::Mipsf32: return "mipsf32";
    case Arch::Mipsf32el: return "mipsf32el";
    case Arch::Mipsf64: return "mipsf64";
    case Arch::Mipsf64el: return "mipsf64el";
    case Arch::Mipsf64n8: return "mipsf64n8";
    case Arch::Mipsf64n8el: return "mipsf64n8el";
    case Arch::Mipsn8: return "mipsn8";
    case Arch::Mipsn8el: return "mipsn8el";
    case Arch::Mipsr6: return "mipsr6";
    case Arch::Mipsr6el: return "mipsr6el";
    case Arch::Mips64: return "mips64";
    case Arch::Mips64el: return "mips64el";
    case Arch::Mips64n8: return "mips64n8";
    case Arch::Mips64n8el: return "mips64n8el";
    case Arch::Mips64r6: return "mips64r6";
    case Arch::Mips64r6el: return "mips64r6el";
    case Arch::Powerpc: return "powerpc";
    case Arch::Powerpc64: return "powerpc64";
    case Arch::Powerpc64le: return "powerpc64le";
    case Arch::Riscv32: return "riscv32";
    case Arch::Riscv64: return "riscv64";
    case Arch::S390x: return "s390x";
    case Arch::Sparc: return "sparc";
    case Arch::Sparc64: return "sparc64";
    }
    return "";
}

const char *abiName(Abi abi) {
    switch (abi) {
    case Abi::None: return "none";
    case Abi::Android: return "android";
    case Abi::Gnu: return "gnu";
    case Abi::Gnusf: return "gnusf";
    case Abi::Gnun32: return "gnun32";
    case Abi::Gnun32sf: return "gnun32sf";
    case Abi::Gnux32: return "gnux32";
    case Abi::Musl: return "musl";
    case Abi::Muslsf: return "muslsf";
    case Abi::Muslf32: return "muslf32";
    case Abi::Musln32: return "musln32";
    case Abi::Musln32sf: return "musln32sf";
    case Abi::Muslx32: return "muslx32";
    case Abi::Sf: return "sf";
    case Abi::N32sf: return "n32sf";
    }
    return "";
}

ArchFamily archFamily(Arch arch) {
    switch (arch) {
    case Arch::X86_64:
    case Arch::X86: return ArchFamily::X86;
    case Arch::Aarch64:
    case Arch::Aarch64be: return ArchFamily::Aarch64;
    case Arch::Arm:
    case Arch::Armeb:
    case Arch::Thumb:
    case Arch::Thumbeb: return ArchFamily::Arm;
    case Arch::Wasm32:
    case Arch::Wasm64: return ArchFamily::Wasm;
    case Arch::Hexagon: return ArchFamily::Hexagon;
    case Arch::Loongarch32:
    case Arch::Loongarch64: return ArchFamily::Loongarch;
    case Arch::Mips:
    case Arch::Mipsel:
    case Arch::Mipsf32:
    case Arch::Mipsf32el:
    case Arch::Mipsf64:
    case Arch::Mipsf64el:
    case Arch::Mipsf64n8:
    case Arch::Mipsf64n8el:
    case Arch::Mipsn8:
    case Arch::Mipsn8el:
    case Arch::Mipsr6:
    case Arch::Mipsr6el:
    case Arch::Mips64:
    case Arch::Mips64el:
    case Arch::Mips64n8:
    case Arch::Mips64n8el:
    case Arch::Mips64r6:
    case Arch::Mips64r6el: return ArchFamily::Mips;
    case Arch::Powerpc:
    case Arch::Powerpc64:
    case Arch::Powerpc64le: return ArchFamily::Powerpc;
    case Arch::Riscv32:
    case Arch::Riscv64: return ArchFamily::Riscv;
    case Arch::S390x: return ArchFamily::S390x;
    case Arch::Sparc:
    case Arch::Sparc64: return ArchFamily::Sparc;
    }
    return ArchFamily::X86;
}

FloatAbi floatAbi(Abi abi) {
    switch (abi) {
    case Abi::Gnusf:
    case Abi::Gnun32sf:
    case Abi::Muslsf:
    case Abi::Musln32sf:
    case Abi::Sf:
    case Abi::N32sf: return FloatAbi::Soft;
    case Abi::Muslf32: return FloatAbi::Hard32;
    case Abi::None:
    case Abi::Gnu:
    case Abi::Gnun32:
    case Abi::Gnux32:
    case Abi::Musl:
    case Abi::Musln32:
    case Abi::Android:
    case Abi::Muslx32: return FloatAbi::Hard64;
    }
    return FloatAbi::Hard64;
}

bool isBigEndian(Arch arch) {
    switch (arch) {
    case Arch::Aarch64be:
    case Arch::Armeb:
    case Arch::Thumbeb:
    case Arch::Mips:
    case Arch::Mipsf32:
    case Arch::Mipsf64:
    case Arch::Mipsf64n8:
    case Arch::Mipsn8:
    case Arch::Mipsr6:
    case Arch::Mips64:
    case Arch::Mips64n8:
    case Arch::Mips64r6:
    case Arch::Powerpc:
    case Arch::Powerpc64:
    case Arch::S390x:
    case Arch::Sparc:
    case Arch::Sparc64: return true;
    case Arch::X86_64:
    case Arch::Aarch64:
    case Arch::Wasm32:
    case Arch::Wasm64:
    case Arch::X86:
    case Arch::Arm:
    case Arch::Thumb:
    case Arch::Hexagon:
    case Arch::Loongarch32:
    case Arch::Loongarch64:
    case Arch::Mipsel:
    case Arch::Mipsf32el:
    case Arch::Mipsf64el:
    case Arch::Mipsf64n8el:
    case Arch::Mipsn8el:
    case Arch::Mipsr6el:
    case Arch::Mips64el:
    case Arch::Mips64n8el:
    case Arch::Mips64r6el:
    case Arch::Powerpc64le:
    case Arch::Riscv32:
    case Arch::Riscv64: return false;
    }
    return false;
}

bool isIos(const Target &target) {
    return target.os == Os::Ios || target.os == Os::IosSimulator;
}

bool isBsd(const Target &target) {
    return target.os == Os::Freebsd || target.os == Os::Netbsd || target.os == Os::Openbsd;
}

unsigned pointerBits(const Target &target) {
    switch (target.arch) {
    case Arch::Aarch64:
    case Arch::Aarch64be:
    case Arch::Wasm64:
    case Arch::Loongarch64:
    case Arch::Powerpc64:
    case Arch::Powerpc64le:
    case Arch::Riscv64:
    case Arch::S390x:
    case Arch::Sparc64: return 64;
    case Arch::X86_64: return target.abi == Abi::Gnux32 || target.abi == Abi::Muslx32 ? 32 : 64;
    case Arch::Mips64:
    case Arch::Mips64el:
    case Arch::Mips64n8:
    case Arch::Mips64n8el:
    case Arch::Mips64r6:
    case Arch::Mips64r6el:
        return target.abi == Abi::Gnun32 || target.abi == Abi::Gnun32sf || target.abi == Abi::Musln32 ||
                       target.abi == Abi::Musln32sf || target.abi == Abi::N32sf
                   ? 32
                   : 64;
    case Arch::Wasm32:
    case Arch::X86:
    case Arch::Arm:
    case Arch::Armeb:
    case Arch::Thumb:
    case Arch::Thumbeb:
    case Arch::Hexagon:
    case Arch::Loongarch32:
    case Arch::Mips:
    case Arch::Mipsel:
    case Arch::Mipsf32:
    case Arch::Mipsf32el:
    case Arch::Mipsf64:
    case Arch::Mipsf64el:
    case Arch::Mipsf64n8:
    case Arch::Mipsf64n8el:
    case Arch::Mipsn8:
    case Arch::Mipsn8el:
    case Arch::Mipsr6:
    case Arch::Mipsr6el:
    case Arch::Powerpc:
    case Arch::Riscv32:
    case Arch::Sparc: return 32;
    }
    return 64;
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

    bool bsd = os == "freebsd" || os == "netbsd" || os == "openbsd";
    if (!osVersion.empty() && os != "macos" && os != "windows" && !bsd) {
        error = "target '" + name + "' has an operating system version, which tonic accepts only for macos, windows and the BSDs";
        return false;
    }
    target.abi = Abi::None;
    target.osVersion = {0, 0, 0};
    target.glibc = {0, 0, 0};
    target.androidApi = 0;
    target.windowsVersion = defaultWindowsVersion;
    target.isDarwin = false;
    target.hasOsVersion = !osVersion.empty();
    target.isWindows = false;
    const std::string arch_text = archName(arch);

    if (os == "linux") {
        if (abiName.empty()) {
            abiName = findLibcTarget(arch, Os::Linux, Abi::Gnu) ? "gnu" : "musl";
        }
        abiName = canonicalAbi(arch, abiName);
        target.os = Os::Linux;
        target.arch = arch;
        target.flavor = LinkerFlavor::Elf;
        if (llvm::StringRef(abi).starts_with("android")) {
            const LibcTarget *row = findLibcTarget(arch, Os::Linux, Abi::Android);
            if (!row) {
                error = "unsupported target '" + name + "': Android is not yet supported on " + arch_text;
                return false;
            }
            llvm::StringRef level = llvm::StringRef(abi).drop_front(7);
            target.androidApi = row->oldestOs.major;
            if (!level.empty()) {
                level.consume_front(".");
                if (!parseNumber(level.str(), target.androidApi)) {
                    error = "invalid Android API level in '" + name + "'";
                    return false;
                }
            }
            if (target.androidApi < row->oldestOs.major || target.androidApi > 37) {
                error = "unsupported Android API level in '" + name + "', expected 29 through 37";
                return false;
            }
            target.abi = Abi::Android;
            target.libc = Libc::Bionic;
            target.clangTriple = arch_text + "-unknown-linux-android" + std::to_string(target.androidApi);
            target.name = arch_text + "-linux-android";
            return true;
        }
        if (abiName == "none" && abiVersion.empty() && isHostArch(arch)) {
            target.libc = Libc::None;
            target.clangTriple = arch_text + "-unknown-linux-unknown";
            target.name = arch_text + "-linux-none";
            return true;
        }
        Abi chosen;
        const LibcTarget *row = parseAbi(abiName, chosen) ? findLibcTarget(arch, Os::Linux, chosen) : nullptr;
        if (row && (isGlibcAbi(chosen) || abiVersion.empty())) {
            target.abi = chosen;
            target.libc = isGlibcAbi(chosen) ? Libc::Glibc : Libc::Musl;
            if (target.libc == Libc::Glibc) {
                target.glibc = startingGlibc(arch, chosen);
                Version oldest = row->oldestGlibc;
                if (oldest.major > target.glibc.major || (oldest.major == target.glibc.major && oldest.minor > target.glibc.minor)) {
                    target.glibc = oldest;
                }
                if (!abiVersion.empty() && !parseGlibcVersion(abiVersion, target.glibc, error)) {
                    return false;
                }
            }
            target.clangTriple = llvmArchName(arch) + "-unknown-linux-" + llvmAbiName(arch, chosen);
            target.name = arch_text + "-linux-" + abiName;
            return true;
        }
    }
    if (bsd) {
        Os system = os == "freebsd" ? Os::Freebsd : os == "netbsd" ? Os::Netbsd : Os::Openbsd;
        Abi chosen = Abi::None;
        bool armTriple = archFamily(arch) == ArchFamily::Arm;
        bool known = true;
        if (abi.empty()) {
            if (system == Os::Netbsd && (arch == Arch::Mips64 || arch == Arch::Mips64el)) chosen = Abi::Sf;
            if (system == Os::Openbsd && arch == Arch::Arm) chosen = Abi::Sf;
        } else if (abi == "none" || (armTriple && abi == "eabihf")) {
            chosen = Abi::None;
        } else if (armTriple && abi == "eabi") {
            chosen = Abi::Sf;
        } else if (abi == "muslabin32" && isMips64Arch(arch)) {
            chosen = Abi::N32sf;
        } else {
            known = abi == "sf" || abi == "n32sf";
            chosen = abi == "sf" ? Abi::Sf : Abi::N32sf;
        }
        const LibcTarget *row = known ? findLibcTarget(arch, system, chosen) : nullptr;
        if (row) {
            Version oldest = row->oldestOs;
            Version minimum = system == Os::Freebsd ? Version{14, 0, 0} : system == Os::Netbsd ? Version{10, 1, 0} : Version{7, 9, 0};
            auto older = [](const Version &left, const Version &right) {
                return left.major != right.major ? left.major < right.major : left.minor != right.minor ? left.minor < right.minor : left.patch < right.patch;
            };
            if (older(minimum, oldest)) {
                minimum = oldest;
            }
            if (!osVersion.empty()) {
                Version maximum = {0, 0, 0};
                bool hasMaximum = false;
                if (!parseVersionRange(osVersion, minimum, maximum, hasMaximum)) {
                    error = "'" + osVersion + "' is not a " + os + " version range";
                    return false;
                }
                if (older(minimum, oldest)) {
                    error = "target '" + name + "' needs " + os + " " + std::to_string(oldest.major) + "." + std::to_string(oldest.minor) + " or newer";
                    return false;
                }
            }
            target.os = system;
            target.arch = arch;
            target.abi = chosen;
            target.flavor = LinkerFlavor::Elf;
            target.libc = system == Os::Freebsd ? Libc::Freebsd : system == Os::Netbsd ? Libc::Netbsd : Libc::Openbsd;
            target.osVersion = minimum;
            std::string suffix = chosen == Abi::None ? "" : std::string("-") + ::abiName(chosen);
            target.name = arch_text + "-" + os + suffix;
            target.clangTriple = llvmArchName(arch) + "-unknown-" + os + std::to_string(minimum.major) + "." + std::to_string(minimum.minor) + "." +
                                 std::to_string(minimum.patch) + "-" + llvmAbiName(arch, chosen);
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
        target.abi = Abi::Gnu;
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

static bool parseIosTarget(const std::string &name, llvm::StringRef arch, llvm::StringRef system, Target &target, std::string &error) {
    error = "unsupported target '" + name + "'";
    bool triple = system.consume_front("apple-");
    system.consume_front("ios");
    bool simulator = triple ? system.consume_back("-simulator") : system.consume_front("-simulator");
    if (!triple && !system.empty() && !system.consume_front("."))
        return false;
    Arch parsed;
    if (!parseArch(arch.str(), parsed))
        return false;
    Os os = simulator ? Os::IosSimulator : Os::Ios;
    const LibcTarget *row = findLibcTarget(parsed, os, Abi::None);
    if (!row) {
        if (parsed == Arch::X86_64 || parsed == Arch::X86)
            error += ": the Intel iOS simulator is not yet supported";
        return false;
    }
    Version minimum = row->oldestOs;
    if (name.back() == '.' || (!system.empty() && !parseSemanticVersion(system.str(), minimum)) ||
        minimum.major >= 1000 || minimum.minor >= 100 || minimum.patch >= 100)
        return false;
    if (minimum.major < row->oldestOs.major || (minimum.major == row->oldestOs.major && minimum.minor < row->oldestOs.minor)) {
        error += ": iOS 17.4 or newer is required because libc++ uses private __ulock functions on earlier versions";
        return false;
    }
    error.clear();
    target = {};
    target.arch = parsed;
    target.os = os;
    target.osVersion = minimum;
    target.hasOsVersion = !system.empty();
    target.libc = Libc::Darwin;
    target.flavor = LinkerFlavor::MachO;
    target.isDarwin = true;
    target.name = simulator ? "aarch64-ios-simulator" : "aarch64-ios";
    target.clangTriple = "arm64-apple-ios" + std::to_string(minimum.major) + "." + std::to_string(minimum.minor) + "." +
                         std::to_string(minimum.patch) + (simulator ? "-simulator" : "");
    return true;
}

bool parseTarget(const std::string &name, Target &target, std::string &error) {
    auto [arch, system] = llvm::StringRef(name).split('-');
    if (system.starts_with("ios") || system.starts_with("apple-ios"))
        return parseIosTarget(name, arch, system, target, error);
    target.usesDarwinVersion = false;
    if (parseTonicTarget(name, target, error)) {
        return true;
    }
    std::string converted;
    std::string ignored;
    bool usesDarwinVersion = false;
    if (!fromTriple(name, converted, usesDarwinVersion)) {
        return false;
    }
    if (!parseTonicTarget(converted, target, ignored)) {
        if (converted.find("-linux-android") != std::string::npos)
            error = ignored;
        return false;
    }
    target.usesDarwinVersion = usesDarwinVersion;
    target.hasOsVersion = target.hasOsVersion && !usesDarwinVersion;
    return true;
}
