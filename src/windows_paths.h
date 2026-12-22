#pragma once

#include "llvm/ADT/StringRef.h"

#include <string>
#include <vector>

void addWorkingDirectoryAliases(std::vector<std::string> &arguments, llvm::StringRef workingDirectory, const std::vector<std::string> &inputs);
