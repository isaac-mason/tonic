#pragma once

#include "sysroot.h"
#include "target.h"

#include <string>
#include <vector>

extern const char *const mingwAlwaysLinkedLibraries[];
extern const unsigned mingwAlwaysLinkedLibraryCount;

bool mingwImportLibraryAvailable(const Target &target, const Sysroot &sysroot, const std::string &name);
bool generateMingwImportLibrary(const Target &target, const Sysroot &sysroot, const std::string &compiler, const std::string &directory, const std::string &name, std::vector<std::string> &paths, std::string &error);
