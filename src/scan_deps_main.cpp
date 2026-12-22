#include "driver.h"

#include "clang/Driver/ToolChain.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Allocator.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/LLVMDriver.h"
#include "llvm/Support/StringSaver.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/TargetParser/Triple.h"

#include <string>
#include <vector>

int clang_scan_deps_main(int argc, char **argv, const llvm::ToolContext &);

namespace {

llvm::cl::TokenizerCallback hostTokenizer() {
    return llvm::Triple(llvm::sys::getProcessTriple()).isOSWindows() ? llvm::cl::TokenizeWindowsCommandLine : llvm::cl::TokenizeGNUCommandLine;
}

}

int scanDepsMain(const char *argv0, int argc, char **argv) {
    llvm::BumpPtrAllocator allocator;
    llvm::StringSaver saver(allocator);
    std::vector<std::string> command{"clang-scan-deps"};
    std::vector<const char *> compiler;
    bool separated = false;
    for (int i = 0; i < argc; i++) {
        llvm::SmallVector<const char *, 64> expanded{argv[i]};
        if (!separated) {
            llvm::cl::ExpandResponseFiles(saver, hostTokenizer(), expanded);
        }
        for (const char *word : expanded) {
            if (separated) {
                compiler.push_back(word);
            } else {
                command.push_back(word);
                separated = command.back() == "--";
            }
        }
    }

    if (!compiler.empty()) {
        llvm::StringRef mode = compiler.size() > 1 ? compiler[1] : "";
        std::vector<std::string> arguments;
        if (mode != "cc" && mode != "c++") {
            mode = "";
            if (const char *driverMode = clang::driver::ToolChain::getTargetAndModeFromProgramName(compiler[0]).DriverMode) {
                arguments.push_back(driverMode);
            }
        }
        arguments.insert(arguments.end(), compiler.begin() + (mode.empty() ? 1 : 2), compiler.end());
        std::vector<char *> pointers;
        for (std::string &argument : arguments) {
            pointers.push_back(argument.data());
        }
        size_t before = command.size();
        int status = driverCommand(argv0, static_cast<int>(pointers.size()), pointers.data(), mode == "c++", command);
        if (status != 0 || command.size() == before) {
            return status;
        }
    }

    std::vector<char *> pointers;
    for (std::string &word : command) {
        pointers.push_back(word.data());
    }
    return clang_scan_deps_main(static_cast<int>(pointers.size()), pointers.data(), {argv0, nullptr, false});
}
