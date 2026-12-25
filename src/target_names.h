#pragma once

#include <string>

#include "target.h"

struct LibcTarget {
    Arch arch;
    Os os;
    Abi abi;
    Version oldestOs;
    Version oldestGlibc;
};

extern const LibcTarget libcTargets[];
extern const unsigned libcTargetCount;

const LibcTarget *findLibcTarget(Arch arch, Os os, Abi abi);
std::string linuxHeadersName(const Target &target);
std::string libcHeadersName(const Target &target);
std::string muslArchName(const Target &target);
std::string muslFamilyName(const Target &target);
bool usesMuslTime32(const Target &target);
std::string abilistName(const Target &target);
std::string dynamicLinkerPath(const Target &target);
std::string linkerEmulation(const Target &target);
const char *obstacle(const Target &target, bool linking);
