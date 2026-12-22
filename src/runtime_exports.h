#pragma once

#include "llvm/ADT/StringRef.h"

#include <string>
#include <vector>

bool writeRuntimeExports(const std::string &archive, const std::vector<std::string> &extraFiles, const std::string &output,
                         std::string &error);
