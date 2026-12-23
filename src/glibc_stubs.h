#pragma once

#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <string>
#include <vector>

bool chooseGlibcVersion(const std::string &libc, Target &target, bool usesHost, std::string &error);
bool generateGlibcStubs(PieceSession &session, const Target &target, const Sysroot &sysroot, const std::string &compiler, const std::string &directory, std::vector<std::string> &libraries, std::string &error);
