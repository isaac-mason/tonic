#pragma once

#include "llvm/ADT/StringRef.h"

#include <string>
#include <vector>

#include "target.h"

enum class LibraryRole { None, Libc, Cxx, CompilerRuntime, Unwinder, CompilerRuntimeAndUnwinder };
enum class LibraryKind { Missing, Static, Shared };

std::string sharedCxxFile(const Target &target);
std::string sharedCxxLinkFile(const Target &target);
LibraryRole libraryRole(const Target &target, llvm::StringRef name);
LibraryKind findLibrary(const Target &target, llvm::StringRef name, const std::vector<std::string> &directories, bool staticOnly);
bool isSharedLibrary(const Target &target, const std::string &path, const std::vector<std::string> &directories);
