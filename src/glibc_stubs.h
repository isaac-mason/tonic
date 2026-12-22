#pragma once

#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <string>
#include <vector>

bool supportedGlibcVersions(const std::string &libc, Arch arch, std::vector<Version> &versions, std::string &error);
bool checkGlibcVersion(const std::string &libc, const Target &target, std::string &error);
bool generateGlibcStubs(PieceSession &session, const Target &target, const Sysroot &sysroot, const std::string &compiler, const std::string &directory, std::vector<std::string> &libraries, std::string &error);
