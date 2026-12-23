#include "driver.h"

#include "clang/Driver/ToolChain.h"
#include "clang/Tooling/JSONCompilationDatabase.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/Allocator.h"
#include "llvm/Support/CommandLine.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/FileUtilities.h"
#include "llvm/Support/LLVMDriver.h"
#include "llvm/Support/StringSaver.h"
#include "llvm/Support/YAMLParser.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/TargetParser/Triple.h"

#include <memory>
#include <string>
#include <system_error>
#include <vector>

int clang_scan_deps_main(int argc, char **argv, const llvm::ToolContext &);

namespace {

llvm::cl::TokenizerCallback hostTokenizer() {
    return llvm::Triple(llvm::sys::getProcessTriple()).isOSWindows() ? llvm::cl::TokenizeWindowsCommandLine : llvm::cl::TokenizeGNUCommandLine;
}

int addDriverCommand(const char *argv0, llvm::ArrayRef<std::string> compiler, std::vector<std::string> &command) {
    llvm::StringRef mode = compiler.size() > 1 ? llvm::StringRef(compiler[1]) : "";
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
    return driverCommand(argv0, static_cast<int>(pointers.size()), pointers.data(), mode == "c++", command);
}

std::string *findDatabase(std::vector<std::string> &command, std::string &prefix) {
    std::string *found = nullptr;
    for (size_t i = 1; i < command.size() && command[i] != "--"; i++) {
        llvm::StringRef word = command[i];
        if (!word.consume_front("--")) {
            word.consume_front("-");
        }
        if (word == command[i] || !word.consume_front("compilation-database")) {
            continue;
        }
        if (word.starts_with("=")) {
            found = &command[i];
            prefix = "-compilation-database=";
        } else if (word.empty() && i + 1 < command.size()) {
            found = &command[++i];
            prefix = "";
        }
    }
    return found;
}

void writeEntry(llvm::raw_ostream &stream, const clang::tooling::CompileCommand &entry, llvm::ArrayRef<std::string> words) {
    using llvm::yaml::escape;
    stream << "{ \"directory\": \"" << escape(entry.Directory) << "\", \"file\": \"" << escape(entry.Filename) << "\"";
    if (!entry.Output.empty()) {
        stream << ", \"output\": \"" << escape(entry.Output) << "\"";
    }
    stream << ", \"arguments\": [";
    const char *separator = "\"";
    for (const std::string &word : words) {
        stream << separator << escape(word) << "\"";
        separator = ", \"";
    }
    stream << "]}";
}

bool rewriteDatabase(const char *argv0, const clang::tooling::CompilationDatabase &database, llvm::raw_ostream &stream) {
    bool complete = true;
    auto report = [&](const std::string &path, std::error_code code) {
        llvm::errs() << "tonic: " << path << ": " << code.message() << '\n';
        complete = false;
    };
    llvm::SmallString<256> start;
    if (std::error_code code = llvm::sys::fs::current_path(start)) {
        report(".", code);
        return false;
    }
    const char *separator = "[\n";
    for (const clang::tooling::CompileCommand &entry : database.getAllCompileCommands()) {
        std::vector<std::string> words;
        if (std::error_code code = llvm::sys::fs::set_current_path(entry.Directory)) {
            report(entry.Directory, code);
            continue;
        }
        bool read = !entry.CommandLine.empty() && addDriverCommand(argv0, entry.CommandLine, words) == 0 && !words.empty();
        if (std::error_code code = llvm::sys::fs::set_current_path(start)) {
            report(std::string(start), code);
            break;
        }
        if (!read) {
            complete = false;
            continue;
        }
        stream << separator;
        writeEntry(stream, entry, words);
        separator = ",\n";
    }
    stream << (llvm::StringRef(separator) == ",\n" ? "\n]\n" : "[]\n");
    return complete;
}

}

int scanDepsMain(const char *argv0, int argc, char **argv) {
    llvm::BumpPtrAllocator allocator;
    llvm::StringSaver saver(allocator);
    std::vector<std::string> command{"clang-scan-deps"};
    std::vector<std::string> compiler;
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

    static llvm::FileRemover rewritten;
    bool complete = true;
    std::string prefix;
    if (!compiler.empty()) {
        size_t before = command.size();
        int status = addDriverCommand(argv0, compiler, command);
        if (status != 0 || command.size() == before) {
            return status;
        }
    } else if (std::string *option = findDatabase(command, prefix)) {
        std::string error;
        std::unique_ptr<clang::tooling::JSONCompilationDatabase> database = clang::tooling::JSONCompilationDatabase::loadFromFile(
            llvm::StringRef(*option).substr(prefix.empty() ? 0 : option->find('=') + 1), error, clang::tooling::JSONCommandLineSyntax::AutoDetect);
        if (database) {
            int descriptor = -1;
            llvm::SmallString<256> path;
            if (std::error_code code = llvm::sys::fs::createTemporaryFile("tonic-commands", "json", descriptor, path)) {
                llvm::errs() << "tonic: unable to create a compilation database: " << code.message() << '\n';
                return 1;
            }
            rewritten.setFile(path);
            llvm::raw_fd_ostream stream(descriptor, true);
            complete = rewriteDatabase(argv0, *database, stream);
            stream.close();
            if (std::error_code code = stream.error()) {
                stream.clear_error();
                llvm::errs() << "tonic: " << path << ": " << code.message() << '\n';
                return 1;
            }
            *option = prefix + std::string(path);
        }
    }

    std::vector<char *> pointers;
    for (std::string &word : command) {
        pointers.push_back(word.data());
    }
    int status = clang_scan_deps_main(static_cast<int>(pointers.size()), pointers.data(), {argv0, nullptr, false});
    rewritten.setFile("", false);
    return status == 0 && !complete ? 1 : status;
}
