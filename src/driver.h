#pragma once

#include "lld/Common/Driver.h"
#include "llvm/ADT/ArrayRef.h"

llvm::ArrayRef<lld::DriverDef> lldDrivers();

int ccMain(const char *argv0, int argc, char **argv, bool cpp);
int lldMain(int argc, char **argv);
int scanDepsMain(const char *argv0, int argc, char **argv);

#include <string>
#include <vector>

#include "target.h"

int driverCommand(const char *argv0, int argc, char **argv, bool cpp, std::vector<std::string> &command);
int runCompiler(const std::string &compiler, const std::vector<std::string> &arguments);
int runLinker(LinkerFlavor flavor, const std::vector<std::string> &arguments);
bool runClangPreprocessor(const std::vector<std::string> &arguments, std::string &output, std::string &errors, std::vector<std::string> *dependencies);
