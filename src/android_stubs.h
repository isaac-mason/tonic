#pragma once

#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

bool generateAndroidStubs(PieceSession &session, const Target &target, const Sysroot &sysroot,
                          std::vector<std::string> &libraries, std::string &error);
