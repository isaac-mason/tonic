#include "windows_paths.h"

#ifdef _WIN32

#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Windows/WindowsSupport.h"

void addWorkingDirectoryAliases(std::vector<std::string> &arguments, llvm::StringRef workingDirectory, const std::vector<std::string> &inputs) {
    llvm::SmallString<256> longDirectory;
    if (workingDirectory.contains('~') &&
        !llvm::sys::windows::makeLongFormPath(workingDirectory, longDirectory)) {
        workingDirectory = longDirectory;
        arguments.push_back("-fdebug-prefix-map=" + workingDirectory.str() + "=.");
    }

    llvm::StringSet<> seen;
    for (llvm::StringRef input : inputs) {
        if (!input.contains('~') || !llvm::sys::path::is_absolute(input)) continue;
        auto directory = llvm::sys::path::parent_path(input);
        while (directory.contains('~') && seen.insert(directory).second) {
            llvm::SmallString<256> expanded;
            if (!llvm::sys::windows::makeLongFormPath(directory, expanded)) {
                llvm::sys::path::make_preferred(expanded);
                if (expanded.str().equals_insensitive(workingDirectory)) {
                    arguments.push_back("-fdebug-prefix-map=" + directory.str() + "=.");
                    break;
                }
            }
            directory = llvm::sys::path::parent_path(directory);
        }
    }
}

#else

void addWorkingDirectoryAliases(std::vector<std::string> &, llvm::StringRef, const std::vector<std::string> &) {}

#endif
