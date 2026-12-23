#pragma once

#include "llvm/ADT/StringRef.h"

#include <string>
#include <vector>

std::vector<std::string> workingDirectoryAliases(llvm::StringRef workingDirectory, const std::vector<std::string> &inputs);
