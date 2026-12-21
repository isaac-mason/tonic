#pragma once

#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <string>
#include <vector>

bool generateGlibcStubs(PieceSession &session, const Target &target, const Sysroot &sysroot, const std::string &compiler, const std::string &directory, std::vector<std::string> &libraries, std::string &error);
