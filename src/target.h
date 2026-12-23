#pragma once

#include <string>

enum class LinkerFlavor { Elf, MachO, Coff, Wasm };
enum class Arch { X86_64, Aarch64, Wasm32, Wasm64 };
enum class Os { Linux, Macos, Windows, Freestanding };
enum class Libc { None, Musl, Glibc, Mingw, Darwin };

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
    Libc libc;
    Version glibc;
    unsigned windowsVersion;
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
std::string hostTargetName(bool glibcVersion);
