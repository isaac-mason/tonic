#pragma once

#include "llvm/ADT/ArrayRef.h"

#include <string>
#include <vector>

#include "command_line.h"
#include "sysroot.h"
#include "target.h"

struct SanitizerRuntimes {
    bool ubsan = false;
    bool ubsanCxx = false;
    bool asan = false;
    bool tsan = false;
    bool cxx = false;
};

struct LinkRequest {
    const Target &target;
    const Sysroot &sysroot;
    const std::string &self;
    const LinkOptions &options;
    const SanitizerRuntimes &sanitizers;
    const std::string &resourceDirectory;
    bool omitDebugMap = false;
};

const char *linkerName(LinkerFlavor flavor);
int link(const LinkRequest &request, llvm::ArrayRef<const char *> linkerArguments);
