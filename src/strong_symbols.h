#pragma once

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"

#include <string>

// What ld64's -force_symbols_not_weak_list does, which LLD lacks. dyld binds a weak name to any library of the process that
// has it, so a program could get the standard library of macOS for some names and its own for the others.
bool makeSymbolsStrong(llvm::ArrayRef<std::string> objects, llvm::StringRef list, std::string &error);
