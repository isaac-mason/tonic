#include "target_names.h"

namespace {

const char *osArchName(Arch arch) {
    switch (archFamily(arch)) {
    case ArchFamily::Arm: return "arm";
    case ArchFamily::Aarch64: return "aarch64";
    case ArchFamily::Loongarch: return "loongarch";
    case ArchFamily::Mips: return "mips";
    case ArchFamily::Powerpc: return "powerpc";
    case ArchFamily::Riscv: return "riscv";
    case ArchFamily::Sparc: return "sparc";
    case ArchFamily::X86: return "x86";
    case ArchFamily::Wasm:
    case ArchFamily::Hexagon:
    case ArchFamily::S390x: return archName(arch);
    }
    return "";
}

bool isMips64(Arch arch) {
    return arch == Arch::Mips64 || arch == Arch::Mips64el || arch == Arch::Mips64n8 || arch == Arch::Mips64n8el ||
           arch == Arch::Mips64r6 || arch == Arch::Mips64r6el;
}

bool isMipsR6(Arch arch) {
    return arch == Arch::Mipsr6 || arch == Arch::Mipsr6el || arch == Arch::Mips64r6 || arch == Arch::Mips64r6el;
}

bool isMipsN8(Arch arch) {
    return arch == Arch::Mipsf64n8 || arch == Arch::Mipsf64n8el || arch == Arch::Mipsn8 || arch == Arch::Mipsn8el ||
           arch == Arch::Mips64n8 || arch == Arch::Mips64n8el || isMipsR6(arch);
}

bool isN32(Abi abi) {
    return abi == Abi::Gnun32 || abi == Abi::Gnun32sf || abi == Abi::Musln32 || abi == Abi::Musln32sf || abi == Abi::N32sf;
}

bool isX32(Abi abi) {
    return abi == Abi::Gnux32 || abi == Abi::Muslx32;
}

const char *muslHeadersArchName(Arch arch) {
    if (arch == Arch::X86) return "x86";
    if (isMips64(arch)) return "mips64";
    switch (arch) {
    case Arch::X86_64: return "x86_64";
    case Arch::Aarch64:
    case Arch::Aarch64be: return "aarch64";
    case Arch::Arm:
    case Arch::Armeb:
    case Arch::Thumb:
    case Arch::Thumbeb: return "arm";
    case Arch::Hexagon: return "hexagon";
    case Arch::Loongarch64: return "loongarch64";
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
    case Arch::Mipsr6el: return "mips";
    case Arch::Powerpc: return "powerpc";
    case Arch::Powerpc64:
    case Arch::Powerpc64le: return "powerpc64";
    case Arch::Riscv32: return "riscv32";
    case Arch::Riscv64: return "riscv64";
    case Arch::S390x: return "s390x";
    case Arch::X86:
    case Arch::Mips64:
    case Arch::Mips64el:
    case Arch::Mips64n8:
    case Arch::Mips64n8el:
    case Arch::Mips64r6:
    case Arch::Mips64r6el:
    case Arch::Wasm32:
    case Arch::Wasm64:
    case Arch::Loongarch32:
    case Arch::Sparc:
    case Arch::Sparc64: return "";
    }
    return "";
}

const char *glibcHeadersArchName(Arch arch) {
    if (arch == Arch::Powerpc64le) return "powerpc";
    ArchFamily family = archFamily(arch);
    if (family == ArchFamily::Aarch64 || family == ArchFamily::Arm || family == ArchFamily::Loongarch || family == ArchFamily::Mips ||
        family == ArchFamily::Riscv || family == ArchFamily::Sparc || family == ArchFamily::X86) {
        return osArchName(arch);
    }
    return archName(arch);
}

}

const LibcTarget *findLibcTarget(Arch arch, Os os, Abi abi) {
    for (unsigned i = 0; i < libcTargetCount; i++) {
        if (libcTargets[i].arch == arch && libcTargets[i].os == os && libcTargets[i].abi == abi) {
            return &libcTargets[i];
        }
    }
    return nullptr;
}

std::string linuxHeadersName(const Target &target) {
    return std::string(osArchName(target.arch)) + "-linux-any";
}

std::string libcHeadersName(const Target &target) {
    std::string arch = archName(target.arch);
    switch (target.libc) {
    case Libc::None:
        return "";
    case Libc::Bionic:
        return target.name;
    case Libc::Musl:
        return std::string(muslHeadersArchName(target.arch)) + "-linux-" +
               (isN32(target.abi) ? "musln32" : isX32(target.abi) ? "muslx32" : "musl");
    case Libc::Glibc:
        return std::string(glibcHeadersArchName(target.arch)) + "-linux-gnu";
    case Libc::Mingw:
        return arch + "-windows-gnu";
    case Libc::Darwin:
        return "any-darwin-any";
    case Libc::Freebsd:
        return std::string(target.arch == Arch::Powerpc64le ? "powerpc64" : archName(target.arch)) + "-freebsd-none";
    case Libc::Netbsd:
        if (target.arch == Arch::Armeb) arch = "arm";
        else if (target.arch == Arch::Aarch64be) arch = "aarch64";
        else if (target.arch == Arch::Mipsel || target.arch == Arch::Mipsf32 || target.arch == Arch::Mipsf32el ||
                 target.arch == Arch::Mips64 || target.arch == Arch::Mips64el) arch = "mips";
        return arch + "-netbsd-none";
    case Libc::Openbsd:
        return arch + "-openbsd-none";
    }
    return "";
}

std::string muslArchName(const Target &target) {
    if (isN32(target.abi)) return "mipsn32";
    if (isX32(target.abi)) return "x32";
    if (target.arch == Arch::X86) return "i386";
    if (isMips64(target.arch)) return "mips64";
    return muslHeadersArchName(target.arch);
}

std::string muslFamilyName(const Target &target) {
    return osArchName(target.arch);
}

bool usesMuslTime32(const Target &target) {
    std::string name = muslArchName(target);
    return name == "arm" || name == "i386" || name == "mips" || name == "mipsn32" || name == "powerpc";
}

std::string abilistName(const Target &target) {
    const char *os = "linux";
    if (target.os == Os::Freebsd) os = "freebsd";
    else if (target.os == Os::Netbsd) os = "netbsd";
    else if (target.os == Os::Openbsd) os = "openbsd";
    return std::string(archName(target.arch)) + "-" + os + "-" + abiName(target.abi);
}

std::string dynamicLinkerPath(const Target &target) {
    switch (target.libc) {
    case Libc::None:
    case Libc::Mingw:
        return "";
    case Libc::Darwin:
        return "/usr/lib/dyld";
    case Libc::Freebsd:
        return "/libexec/ld-elf.so.1";
    case Libc::Netbsd:
        return "/libexec/ld.elf_so";
    case Libc::Openbsd:
        return "/usr/libexec/ld.so";
    case Libc::Bionic:
        return "/system/bin/linker64";
    case Libc::Musl:
    case Libc::Glibc:
        break;
    }
    bool musl = target.libc == Libc::Musl;
    FloatAbi floats = floatAbi(target.abi);
    std::string soft = floats == FloatAbi::Soft ? "-sf" : "";
    std::string little = isBigEndian(target.arch) ? "" : "el";
    switch (target.arch) {
    case Arch::Aarch64:
        return musl ? "/lib/ld-musl-aarch64.so.1" : "/lib/ld-linux-aarch64.so.1";
    case Arch::Aarch64be:
        return musl ? "/lib/ld-musl-aarch64_be.so.1" : "/lib/ld-linux-aarch64_be.so.1";
    case Arch::Arm:
    case Arch::Armeb:
    case Arch::Thumb:
    case Arch::Thumbeb: {
        bool big = isBigEndian(target.arch);
        if (musl) return std::string("/lib/ld-musl-arm") + (big ? "eb" : "") + (floats == FloatAbi::Soft ? "" : "hf") + ".so.1";
        return std::string("/lib/ld-linux") + (floats == FloatAbi::Soft ? "" : "-armhf") + ".so.3";
    }
    case Arch::Loongarch32:
    case Arch::Loongarch64: {
        bool wide = target.arch == Arch::Loongarch64;
        if (musl) return std::string("/lib/ld-musl-") + archName(target.arch) + (floats == FloatAbi::Hard32 ? "-sp" : soft) + ".so.1";
        return std::string("/lib") + (wide ? "64" : "32") + "/ld-linux-loongarch-" + (wide ? "lp64" : "ilp32") +
               (floats == FloatAbi::Soft ? "s" : "d") + ".so.1";
    }
    case Arch::Hexagon:
        return "/lib/ld-musl-hexagon.so.1";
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
        if (musl) return std::string("/lib/ld-musl-mips") + (isMipsR6(target.arch) ? "r6" : "") + little + soft + ".so.1";
        return std::string("/lib/ld") + (isMipsN8(target.arch) ? "-linux-mipsn8" : "") + ".so.1";
    case Arch::Mips64:
    case Arch::Mips64el:
    case Arch::Mips64n8:
    case Arch::Mips64n8el:
    case Arch::Mips64r6:
    case Arch::Mips64r6el:
        if (musl) return std::string("/lib/ld-musl-mips") + (isN32(target.abi) ? "n32" : "64") + (isMipsR6(target.arch) ? "r6" : "") + little + soft + ".so.1";
        return std::string("/lib") + (isN32(target.abi) ? "32" : "64") + "/ld" + (isMipsN8(target.arch) ? "-linux-mipsn8" : "") + ".so.1";
    case Arch::Powerpc:
        return musl ? "/lib/ld-musl-powerpc" + soft + ".so.1" : "/lib/ld.so.1";
    case Arch::Powerpc64:
        return musl ? "/lib/ld-musl-powerpc64.so.1" : "/lib64/ld64.so.1";
    case Arch::Powerpc64le:
        return musl ? "/lib/ld-musl-powerpc64le.so.1" : "/lib64/ld64.so.2";
    case Arch::Riscv32:
    case Arch::Riscv64: {
        bool wide = target.arch == Arch::Riscv64;
        if (musl) return std::string("/lib/ld-musl-") + archName(target.arch) + (floats == FloatAbi::Hard32 ? "-sp" : soft) + ".so.1";
        return std::string("/lib/ld-linux-") + (wide ? "riscv64-lp64" : "riscv32-ilp32") + (floats == FloatAbi::Soft ? "" : "d") + ".so.1";
    }
    case Arch::S390x:
        return musl ? "/lib/ld-musl-s390x.so.1" : "/lib/ld64.so.1";
    case Arch::Sparc:
        return "/lib/ld-linux.so.2";
    case Arch::Sparc64:
        return "/lib64/ld-linux.so.2";
    case Arch::X86:
        return musl ? "/lib/ld-musl-i386.so.1" : "/lib/ld-linux.so.2";
    case Arch::X86_64:
        if (target.abi == Abi::Muslx32) return "/lib/ld-musl-x32.so.1";
        if (target.abi == Abi::Gnux32) return "/libx32/ld-linux-x32.so.2";
        return musl ? "/lib/ld-musl-x86_64.so.1" : "/lib64/ld-linux-x86-64.so.2";
    case Arch::Wasm32:
    case Arch::Wasm64:
        return "";
    }
    return "";
}

std::string linkerEmulation(const Target &target) {
    bool linux = target.os == Os::Linux;
    switch (target.arch) {
    case Arch::Aarch64: return linux ? "aarch64linux" : "aarch64elf";
    case Arch::Aarch64be: return linux ? "aarch64linuxb" : "aarch64elfb";
    case Arch::Arm:
    case Arch::Thumb: return linux ? "armelf_linux_eabi" : "armelf";
    case Arch::Armeb:
    case Arch::Thumbeb: return linux ? "armelfb_linux_eabi" : "armelfb";
    case Arch::Hexagon: return "hexagonelf";
    case Arch::Loongarch32: return "elf32loongarch";
    case Arch::Loongarch64: return "elf64loongarch";
    case Arch::Mips:
    case Arch::Mipsf32:
    case Arch::Mipsf64:
    case Arch::Mipsf64n8:
    case Arch::Mipsn8:
    case Arch::Mipsr6: return "elf32btsmip";
    case Arch::Mipsel:
    case Arch::Mipsf32el:
    case Arch::Mipsf64el:
    case Arch::Mipsf64n8el:
    case Arch::Mipsn8el:
    case Arch::Mipsr6el: return "elf32ltsmip";
    case Arch::Mips64:
    case Arch::Mips64n8:
    case Arch::Mips64r6: return isN32(target.abi) ? "elf32btsmipn32" : "elf64btsmip";
    case Arch::Mips64el:
    case Arch::Mips64n8el:
    case Arch::Mips64r6el: return isN32(target.abi) ? "elf32ltsmipn32" : "elf64ltsmip";
    case Arch::Powerpc: return linux ? "elf32ppclinux" : "elf32ppc";
    case Arch::Powerpc64: return "elf64ppc";
    case Arch::Powerpc64le: return "elf64lppc";
    case Arch::Riscv32: return "elf32lriscv";
    case Arch::Riscv64: return "elf64lriscv";
    case Arch::S390x: return "elf64_s390";
    case Arch::Sparc64: return "elf64_sparc";
    case Arch::X86: return "elf_i386";
    case Arch::X86_64: return isX32(target.abi) ? "elf32_x86_64" : "elf_x86_64";
    case Arch::Sparc:
    case Arch::Wasm32:
    case Arch::Wasm64: return "";
    }
    return "";
}

const char *obstacle(const Target &target, bool linking) {
    switch (target.arch) {
    case Arch::Mipsf32:
    case Arch::Mipsf32el: return "LLVM cannot compile a double for MIPS I";
    case Arch::Sparc: return linking ? "LLD has no 32-bit SPARC" : nullptr;
    case Arch::Sparc64: return linking ? "LLD cannot make the dynamic relocations of 64-bit SPARC" : nullptr;
    case Arch::Mipsr6:
    case Arch::Mipsr6el:
    case Arch::Mips64r6:
    case Arch::Mips64r6el:
        if (!linking || target.libc != Libc::Musl || floatAbi(target.abi) == FloatAbi::Soft) return nullptr;
        return "LLVM cannot compile musl's floating point for MIPS release 6";
    default: return nullptr;
    }
}
