#include "target_flags.h"

namespace {

std::string machineAbi(const Target &target) {
    FloatAbi floats = floatAbi(target.abi);
    const char *suffix = floats == FloatAbi::Soft ? "" : floats == FloatAbi::Hard32 ? "f" : "d";
    switch (target.arch) {
    case Arch::Aarch64:
    case Arch::Aarch64be: return "aapcs";
    case Arch::Arm:
    case Arch::Armeb:
    case Arch::Thumb:
    case Arch::Thumbeb: return "aapcs";
    case Arch::Loongarch64: return std::string("lp64") + (floats == FloatAbi::Soft ? "s" : suffix);
    case Arch::Loongarch32: return std::string("ilp32") + (floats == FloatAbi::Soft ? "s" : suffix);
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
    case Arch::Mipsr6el: return "o32";
    case Arch::Mips64:
    case Arch::Mips64el:
    case Arch::Mips64n8:
    case Arch::Mips64n8el:
    case Arch::Mips64r6:
    case Arch::Mips64r6el:
        return target.abi == Abi::Gnun32 || target.abi == Abi::Gnun32sf || target.abi == Abi::Musln32 ||
                       target.abi == Abi::Musln32sf || target.abi == Abi::N32sf
                   ? "n32"
                   : "n64";
    case Arch::Powerpc64: return target.abi == Abi::Gnu ? "elfv1" : "elfv2";
    case Arch::Powerpc64le: return "elfv2";
    case Arch::Riscv64: return std::string("lp64") + suffix;
    case Arch::Riscv32: return std::string("ilp32") + suffix;
    case Arch::X86_64:
    case Arch::X86:
    case Arch::Wasm32:
    case Arch::Wasm64:
    case Arch::Hexagon:
    case Arch::Powerpc:
    case Arch::S390x:
    case Arch::Sparc:
    case Arch::Sparc64: return "";
    }
    return "";
}

std::string baselineCpu(const Target &target) {
    switch (target.arch) {
    case Arch::Arm:
    case Arch::Armeb:
    case Arch::Thumb:
    case Arch::Thumbeb: return "-mfpu=vfpv3-d16";
    case Arch::Mips:
    case Arch::Mipsel:
    case Arch::Mipsf64:
    case Arch::Mipsf64el:
    case Arch::Mipsf64n8:
    case Arch::Mipsf64n8el:
    case Arch::Mipsn8:
    case Arch::Mipsn8el: return "-march=mips32r2";
    case Arch::Mipsf32:
    case Arch::Mipsf32el: return "-march=mips1";
    case Arch::Mipsr6:
    case Arch::Mipsr6el: return "-march=mips32r6";
    case Arch::Mips64: return target.os == Os::Openbsd ? "-march=octeon" : "-march=mips64r2";
    case Arch::Mips64el:
    case Arch::Mips64n8:
    case Arch::Mips64n8el: return "-march=mips64r2";
    case Arch::Mips64r6:
    case Arch::Mips64r6el: return "-march=mips64r6";
    case Arch::Powerpc: return target.os == Os::Openbsd ? "-mcpu=750" : "-mcpu=ppc";
    case Arch::Powerpc64:
        if (target.os == Os::Openbsd) return "-mcpu=pwr9";
        return target.os == Os::Linux || target.os == Os::Freebsd ? "-mcpu=pwr8" : "-mcpu=ppc64";
    case Arch::Powerpc64le: return "-mcpu=pwr8";
    case Arch::Riscv32: return "-march=rv32gc";
    case Arch::Riscv64: return "-march=rv64gc";
    case Arch::S390x: return "-march=arch11";
    case Arch::Sparc: return target.os == Os::Linux ? "-mcpu=v9" : "-mcpu=v8";
    case Arch::Sparc64: return "-mcpu=ultrasparc";
    case Arch::X86: return "-march=pentium4";
    case Arch::Hexagon: return "-mcpu=hexagonv68";
    case Arch::Loongarch32: return "-march=la32v1.0";
    case Arch::Loongarch64: return "-march=la64v1.0";
    case Arch::X86_64:
    case Arch::Aarch64:
    case Arch::Aarch64be:
    case Arch::Wasm32:
    case Arch::Wasm64: return "";
    }
    return "";
}

void addFloatFlags(const Target &target, std::vector<std::string> &flags) {
    FloatAbi floats = floatAbi(target.abi);
    bool soft = floats == FloatAbi::Soft;
    switch (archFamily(target.arch)) {
    case ArchFamily::Arm:
        flags.push_back(soft ? "-mfloat-abi=softfp" : "-mfloat-abi=hard");
        break;
    case ArchFamily::Mips:
        flags.push_back(soft ? "-mfloat-abi=soft" : "-mfloat-abi=hard");
        if (floats == FloatAbi::Hard32) {
            flags.insert(flags.end(), {"-msingle-float", "-mno-odd-spreg"});
        } else if (floats == FloatAbi::Hard64) {
            Arch arch = target.arch;
            bool wide = arch == Arch::Mipsf64 || arch == Arch::Mipsf64el || arch == Arch::Mipsf64n8 || arch == Arch::Mipsf64n8el ||
                        arch == Arch::Mipsr6 || arch == Arch::Mipsr6el || arch == Arch::Mips64 || arch == Arch::Mips64el ||
                        arch == Arch::Mips64n8 || arch == Arch::Mips64n8el || arch == Arch::Mips64r6 || arch == Arch::Mips64r6el;
            if (wide) {
                flags.insert(flags.end(), {"-mfp64", "-modd-spreg"});
            } else if (arch == Arch::Mipsf32 || arch == Arch::Mipsf32el) {
                flags.insert(flags.end(), {"-mfp32", "-mno-odd-spreg"});
            } else {
                flags.insert(flags.end(), {"-mfpxx", "-mno-odd-spreg"});
            }
        }
        break;
    case ArchFamily::Powerpc:
    case ArchFamily::Sparc:
        flags.push_back(soft ? "-mfloat-abi=soft" : "-mfloat-abi=hard");
        break;
    case ArchFamily::S390x:
        flags.push_back(soft ? "-msoft-float" : "-mhard-float");
        break;
    case ArchFamily::X86:
    case ArchFamily::Aarch64:
    case ArchFamily::Wasm:
    case ArchFamily::Hexagon:
    case ArchFamily::Loongarch:
    case ArchFamily::Riscv:
        break;
    }
}

}

std::vector<std::string> targetFlags(const Target &target, bool assembly) {
    std::vector<std::string> flags;
    bool hostArch = target.arch == Arch::X86_64 || target.arch == Arch::Aarch64;
    if (archFamily(target.arch) == ArchFamily::Wasm ||
        (hostArch && !isBsd(target) && target.abi != Abi::Gnux32 && target.abi != Abi::Muslx32)) {
        return flags;
    }
    ArchFamily family = archFamily(target.arch);
    if (target.arch == Arch::Thumb || target.arch == Arch::Thumbeb) {
        flags.push_back(assembly ? "-Wa,-mthumb" : "-mthumb");
    }
    std::string abi = machineAbi(target);
    bool armAssembly = family == ArchFamily::Arm && assembly;
    bool freebsdPowerpc64 = (target.arch == Arch::Powerpc64 || target.arch == Arch::Powerpc64le) && target.os == Os::Freebsd;
    if (!abi.empty() && !armAssembly && !freebsdPowerpc64) {
        flags.push_back("-mabi=" + abi);
    }
    if (family == ArchFamily::Powerpc) {
        flags.insert(flags.end(), {"-mabi=ieeelongdouble", "-Wno-unsupported-abi"});
    }
    if (family == ArchFamily::Hexagon) {
        flags.push_back("-G0");
    }
    addFloatFlags(target, flags);
    Arch arch = target.arch;
    if (arch == Arch::Mipsf64n8 || arch == Arch::Mipsf64n8el || arch == Arch::Mipsn8 || arch == Arch::Mipsn8el ||
        arch == Arch::Mips64n8 || arch == Arch::Mips64n8el) {
        flags.push_back("-mnan=2008");
    }
    if (target.arch == Arch::Powerpc) {
        flags.push_back("-mno-crbits");
    }
    if (arch == Arch::Loongarch32 && floatAbi(target.abi) == FloatAbi::Hard64) {
        flags.push_back("-mfpu=64");
    }
    if (family == ArchFamily::Arm && isBsd(target)) {
        flags.push_back("-march=armv7-a");
    }
    std::string cpu = baselineCpu(target);
    if (!cpu.empty()) {
        flags.push_back(cpu);
    }
    if (floatAbi(target.abi) == FloatAbi::Soft && family != ArchFamily::Arm && !assembly) {
        flags.insert(flags.end(), {"-Xclang", "-msoft-float"});
    }
    return flags;
}
