#pragma once

#include "builtin_job.h"
#include "target.h"

#include "clang/Driver/Compilation.h"
#include "clang/Driver/Job.h"
#include "llvm/Option/Option.h"

#include <functional>
#include <memory>
#include <string>

using MacosLinkRunner = std::function<int(const clang::driver::Command &job, const Target &target, bool omitDebugMap)>;

struct MacosImages {
    const clang::driver::Command *debugJob = nullptr;
    std::shared_ptr<bool> relink;
};

Target linkTarget(const Target &target, const clang::driver::Command &job);
bool checkMacosArchitectures(const clang::driver::Compilation &compilation, std::string &error);
MacosImages replaceMacosJobs(clang::driver::Compilation &compilation, const Target &target, MacosLinkRunner runLink, JobPrinter printLink);
int finishMacosImages(const clang::driver::Compilation &compilation, const Target &target, const MacosImages &images, MacosLinkRunner runLink);
void removeMacosTemporaries(const clang::driver::Compilation &compilation, const llvm::opt::ArgStringList &temporaries);
