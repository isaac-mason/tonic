#pragma once

#include "lld/Common/Driver.h"
#include "llvm/ADT/ArrayRef.h"

llvm::ArrayRef<lld::DriverDef> lldDrivers();

int ccMain(const char *argv0, int argc, char **argv, bool cpp);
int lldMain(int argc, char **argv);
