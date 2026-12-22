#pragma once

#include "clang/Driver/Compilation.h"

#include <string>

#include "command_line.h"
#include "target.h"

void writeCompileDatabase(const clang::driver::Compilation &compilation, const CommandLine &line, const Target &target, const std::string &self);
