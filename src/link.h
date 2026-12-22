#pragma once

#include "llvm/ADT/ArrayRef.h"

#include <string>
#include <vector>

#include "command_line.h"
#include "runtimes.h"
#include "sysroot.h"
#include "target.h"

struct LinkRequest {
    const Target &target;
    const Sysroot &sysroot;
    const std::string &self;
    const LinkOptions &options;
    const RuntimePlan &runtimePlan;
    bool omitDebugMap = false;
};

const char *linkerName(LinkerFlavor flavor);
int link(const LinkRequest &request, llvm::ArrayRef<const char *> linkerArguments);
