#pragma once

#include "target.h"

#include <string>
#include <vector>

struct Sysroot {
    std::string library;
    std::string builtinHeaders;
    std::string libc;
    std::string cxxHeaders;
    std::string cxxabiHeaders;
};

std::string darwinStub(const Sysroot &sysroot, const Target &target);
std::string libraryDirectory(const std::string &executable);
Sysroot locateSysroot(const std::string &executable);
std::vector<std::string> libcIncludeDirectories(const Sysroot &sysroot, const Target &target);
std::vector<std::string> libcDefines(const Target &target);
std::vector<std::string> cxxDefines(const Target &target);
std::string glibcVariant(const Version &version);
std::string dynamicLinkerFileName(const Target &target);
