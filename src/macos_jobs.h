#pragma once

#include "target.h"

#include "clang/Driver/Compilation.h"
#include "clang/Driver/Job.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/STLFunctionalExtras.h"

#include <memory>
#include <string>

using MacosToolRunner = llvm::function_ref<int(const clang::driver::Command &job)>;
using MacosLinkRunner = llvm::function_ref<int(const clang::driver::Command &job, const Target &target, bool omitDebugMap)>;

Target linkTarget(const Target &target, const clang::driver::Command &job);
bool checkMacosArchitectures(const clang::driver::Compilation &compilation, std::string &error);
int runMacosJobs(const clang::driver::Compilation &compilation, const Target &target,
                 llvm::ArrayRef<std::unique_ptr<clang::driver::Command>> jobs,
                 MacosToolRunner runTool, MacosLinkRunner runLink);
