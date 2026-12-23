#pragma once

#include "llvm/ADT/STLFunctionalExtras.h"

#include <string>
#include <vector>

struct Target;

namespace clang::driver {
class Compilation;
}

enum class RuntimePlacement {
    LEADING,
    PLAIN,
    WHOLE,
    THUNK,
    DYNAMIC,
};

struct RuntimeInput {
    std::string name;
    RuntimePlacement placement;
};

struct RuntimePlan {
    std::string resourceDirectory;
    std::vector<RuntimeInput> inputs;
    bool cxxLibrary = false;
    bool runtimeSearchPath = true;
    bool threadSanitizer = false;
};

struct RuntimeLink {
    std::vector<std::string> leading;
    std::vector<std::string> trailing;
    bool cxxLibrary = false;
};

using ResolveRuntime = llvm::function_ref<bool(const std::string &name, std::string &path)>;

bool usesThreadSanitizer(const std::vector<std::string> &arguments);
bool interposesLibc(const std::vector<std::string> &arguments);
bool planRuntimes(const clang::driver::Compilation &compilation, const Target &target, bool startFiles, bool defaultLibraries,
                  bool cxx, bool staticLibgcc, RuntimePlan &plan, std::string &error);
void removeRuntimes(const RuntimePlan &plan, std::vector<std::string> &arguments);
bool linkRuntimes(const RuntimePlan &plan, const Target &target, std::vector<std::string> &arguments,
                  ResolveRuntime resolve, RuntimeLink &link);
