#pragma once

#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <string>
#include <vector>

struct BsdLibrary {
    const char *name;
    unsigned sover;
    Version addedIn;
};

std::vector<BsdLibrary> bsdLibraries(const Target &target);
std::string bsdSoname(const Target &target, const BsdLibrary &library);
bool checkBsdVersion(const std::string &libc, const Target &target, std::string &error);
bool generateBsdStubs(PieceSession &session, const Target &target, const Sysroot &sysroot, const std::string &compiler, std::vector<std::string> &libraries, std::string &error);
