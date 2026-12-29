#pragma once

#include <string>

enum class LinkerFlavor { Elf, MachO, Coff, Wasm };
enum class Arch {
    X86_64, Aarch64, Wasm32, Wasm64,
    X86, Aarch64be, Arm, Armeb, Thumb, Thumbeb, Hexagon, Loongarch32, Loongarch64,
    Mips, Mipsel, Mipsf32, Mipsf32el, Mipsf64, Mipsf64el, Mipsf64n8, Mipsf64n8el, Mipsn8, Mipsn8el, Mipsr6, Mipsr6el,
    Mips64, Mips64el, Mips64n8, Mips64n8el, Mips64r6, Mips64r6el,
    Powerpc, Powerpc64, Powerpc64le, Riscv32, Riscv64, S390x, Sparc, Sparc64,
};
enum class ArchFamily { X86, Aarch64, Arm, Wasm, Hexagon, Loongarch, Mips, Powerpc, Riscv, S390x, Sparc };
enum class Os { Linux, Macos, Ios, IosSimulator, Windows, Freestanding, Freebsd, Netbsd, Openbsd };
enum class Abi { None, Gnu, Gnusf, Gnun32, Gnun32sf, Gnux32, Musl, Muslsf, Muslf32, Musln32, Musln32sf, Muslx32, Sf, N32sf, Android };
enum class FloatAbi { Hard64, Hard32, Soft };
enum class Libc { None, Musl, Glibc, Mingw, Darwin, Freebsd, Netbsd, Openbsd, Bionic };

struct Version {
    unsigned major;
    unsigned minor;
    unsigned patch;
};

struct Target {
    std::string name;
    std::string clangTriple;
    LinkerFlavor flavor;
    Arch arch;
    Os os;
    Abi abi;
    Libc libc;
    Version glibc;
    Version osVersion;
    unsigned windowsVersion;
    unsigned androidApi;
    bool isDarwin;
    bool hasOsVersion;
    bool usesDarwinVersion;
    bool isWindows;
};

const Version defaultGlibcVersion = {2, 31, 0};
const unsigned defaultWindowsVersion = 0x0A00;
const Version defaultMacosVersion = {15, 0, 0};

bool parseTarget(const std::string &name, Target &target, std::string &error);
const char *archName(Arch arch);
const char *abiName(Abi abi);
ArchFamily archFamily(Arch arch);
FloatAbi floatAbi(Abi abi);
bool isBigEndian(Arch arch);
bool isIos(const Target &target);
bool isBsd(const Target &target);
unsigned pointerBits(const Target &target);
std::string hostTargetName(bool glibcVersion);
