#pragma once

#include <string>

enum class LinkerFlavor { Elf, MachO, Coff, Wasm };

struct Target {
    std::string clangTriple;
    LinkerFlavor flavor;
    bool isDarwin;
    bool isWindows;
};

bool parseTarget(const std::string &name, Target &target, std::string &error);
