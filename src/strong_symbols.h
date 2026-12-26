#pragma once

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"

#include <string>

// What ld64's -force_symbols_not_weak_list does, which LLD lacks. dyld binds a weak name to any library of the process that
// has it, so a program could get the standard library of macOS for some names and its own for the others.
// LLVM uses its lists only when libc++abi is a library of its own, but without this one std::cout << 1 crashes here too. Its
// other list, weak.exp, would take the types of the standard exceptions from macOS, and then no handler matches a type
// derived from them; tests/faults/shared-cxx-weak-types.patch does that.
bool makeSymbolsStrong(llvm::ArrayRef<std::string> objects, llvm::StringRef list, std::string &error);
