#include "driver.h"

#include "clang/Basic/DiagnosticOptions.h"
#include "clang/Basic/Stack.h"
#include "clang/Driver/Compilation.h"
#include "clang/Driver/Driver.h"
#include "clang/Driver/DriverDiagnostic.h"
#include "clang/Driver/Job.h"
#include "clang/Driver/Tool.h"
#include "clang/Frontend/CompilerInvocation.h"
#include "clang/Frontend/TextDiagnosticPrinter.h"
#include "clang/Frontend/Utils.h"
#include "clang/Options/Options.h"
#include "lld/Common/Driver.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/CrashRecoveryContext.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/Signals.h"
#include "llvm/Support/StringSaver.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/VirtualFileSystem.h"
#include "llvm/Support/raw_ostream.h"
#include "target.h"

#include <stdlib.h>
#include <memory>
#include <string>
#include <vector>

using namespace clang;
using namespace clang::driver;

extern int cc1_main(llvm::ArrayRef<const char *> Argv, const char *Argv0, void *MainAddr);
extern int cc1as_main(llvm::ArrayRef<const char *> Argv, const char *Argv0, void *MainAddr);

namespace {

int executableMarker() {
    return 0;
}

std::string executablePath(const char *argv0) {
    return llvm::sys::fs::getMainExecutable(argv0, reinterpret_cast<void *>(&executableMarker));
}

int runIntegratedTool(llvm::SmallVectorImpl<const char *> &arguments, llvm::IntrusiveRefCntPtr<llvm::vfs::FileSystem> fileSystem) {
    llvm::cl::ResetAllOptionOccurrences();
    llvm::BumpPtrAllocator allocator;
    llvm::cl::ExpansionContext expansion(allocator, llvm::cl::TokenizeGNUCommandLine, fileSystem.get());
    if (llvm::Error error = expansion.expandResponseFiles(arguments)) {
        llvm::errs() << toString(std::move(error)) << '\n';
        return 1;
    }
    llvm::StringRef tool = arguments[1];
    void *marker = reinterpret_cast<void *>(&executableMarker);
    if (tool == "-cc1") {
        return cc1_main(llvm::ArrayRef(arguments).slice(1), arguments[0], marker);
    }
    if (tool == "-cc1as") {
        return cc1as_main(llvm::ArrayRef(arguments).slice(2), arguments[0], marker);
    }
    llvm::errs() << "error: unknown integrated tool '" << tool << "'\n";
    return 1;
}

int runJob(const Command &job, const std::string &self, llvm::IntrusiveRefCntPtr<llvm::vfs::FileSystem> fileSystem) {
    llvm::ArrayRef<const char *> jobArguments = job.getArguments();
    bool integrated = self == job.getExecutable() && !jobArguments.empty() && llvm::StringRef(jobArguments[0]).starts_with("-cc1");
    if (!integrated) {
        std::string message;
        bool failed = false;
        int status = job.Execute({}, &message, &failed);
        if (failed) {
            llvm::errs() << "tonic: " << message << '\n';
        }
        return status;
    }
    llvm::SmallVector<const char *, 128> arguments;
    arguments.push_back(job.getExecutable());
    arguments.append(jobArguments.begin(), jobArguments.end());
    int status = 1;
    llvm::CrashRecoveryContext recovery;
    if (!recovery.RunSafely([&] { status = runIntegratedTool(arguments, fileSystem); })) {
        return recovery.RetCode;
    }
    return status;
}

void clearHostEnvironment() {
    const char *variables[] = {
        "SDKROOT",
        "CPATH",
        "C_INCLUDE_PATH",
        "CPLUS_INCLUDE_PATH",
        "OBJC_INCLUDE_PATH",
        "OBJCPLUS_INCLUDE_PATH",
        "LIBRARY_PATH",
        "COMPILER_PATH",
        "GCC_EXEC_PREFIX",
        "CCC_OVERRIDE_OPTIONS",
        "MACOSX_DEPLOYMENT_TARGET",
        "IPHONEOS_DEPLOYMENT_TARGET",
        "CC_PRINT_OPTIONS",
        "CC_PRINT_HEADERS",
        "CC_LOG_DIAGNOSTICS",
        "SOURCE_DATE_EPOCH",
    };
    for (const char *variable : variables) {
        unsetenv(variable);
    }
}

bool stopsBeforeLinking(const std::vector<std::string> &arguments) {
    for (const std::string &argument : arguments) {
        if (argument == "-c" || argument == "-S" || argument == "-E" || argument == "-fsyntax-only" || argument == "-M" || argument == "-MM") {
            return true;
        }
    }
    return false;
}

const char *flavorProgramName(LinkerFlavor flavor) {
    switch (flavor) {
    case LinkerFlavor::Elf: return "ld.lld";
    case LinkerFlavor::MachO: return "ld64.lld";
    case LinkerFlavor::Coff: return "ld.lld";
    case LinkerFlavor::Wasm: return "wasm-ld";
    }
    return "ld.lld";
}

int link(const Target &target, llvm::ArrayRef<const char *> linkerArguments) {
    std::vector<const char *> arguments;
    arguments.push_back(flavorProgramName(target.flavor));
    arguments.insert(arguments.end(), linkerArguments.begin(), linkerArguments.end());
    lld::Result result = lld::lldMain(arguments, llvm::outs(), llvm::errs(), lldDrivers());
    return result.retCode;
}

}

int ccMain(const char *argv0, int argc, char **argv, bool cpp) {
    noteBottomOfStack();
    clearHostEnvironment();
    llvm::InitializeAllTargets();

    std::string self = executablePath(argv0);
    std::string includeDirectory = std::string(llvm::sys::path::parent_path(llvm::sys::path::parent_path(self))) + "/lib/include";

    std::vector<std::string> userArguments;
    std::string targetName;
    for (int i = 0; i < argc; i++) {
        std::string argument = argv[i];
        if (argument == "-target" && i + 1 < argc) {
            targetName = argv[++i];
        } else if (argument.rfind("--target=", 0) == 0) {
            targetName = argument.substr(9);
        } else {
            userArguments.push_back(argument);
        }
    }

    Target target;
    std::string error;
    if (targetName.empty()) {
        llvm::errs() << "tonic: a -target is required\n";
        return 1;
    }
    if (!parseTarget(targetName, target, error)) {
        llvm::errs() << "tonic: " << error << '\n';
        return 1;
    }

    llvm::SmallString<256> workingDirectory;
    llvm::sys::fs::current_path(workingDirectory);

    std::vector<std::string> arguments;
    arguments.push_back(cpp ? "clang++" : "clang");
    arguments.push_back("-target");
    arguments.push_back(target.clangTriple);
    arguments.push_back("-nostdinc");
    arguments.push_back("-isystem");
    arguments.push_back(includeDirectory);
    arguments.push_back("-fno-ident");
    arguments.push_back("-no-canonical-prefixes");
    arguments.push_back("-ffile-prefix-map=" + std::string(workingDirectory) + "=.");
    arguments.push_back("-Wno-builtin-macro-redefined");
    arguments.push_back("-D__DATE__=\"Jan  1 1970\"");
    arguments.push_back("-D__TIME__=\"00:00:00\"");
    arguments.push_back("-D__TIMESTAMP__=\"Thu Jan  1 00:00:00 1970\"");
    if (target.isWindows) {
        arguments.push_back("-mno-incremental-linker-compatible");
    }
    if (!stopsBeforeLinking(userArguments)) {
        arguments.push_back("-Wno-unused-command-line-argument");
        arguments.push_back("-fuse-ld=lld");
        arguments.push_back("--ld-path=" + self);
        if (target.isDarwin) {
            arguments.push_back("-mlinker-version=1115");
        }
        if (target.isWindows) {
            arguments.push_back("-Wl,--no-insert-timestamp");
        }
        arguments.push_back("-nostdlib");
        if (target.flavor == LinkerFlavor::Elf) {
            arguments.push_back("-static");
        }
        if (target.flavor == LinkerFlavor::Wasm) {
            arguments.push_back("-Wl,--no-entry");
        }
    }
    arguments.insert(arguments.end(), userArguments.begin(), userArguments.end());

    llvm::SmallVector<const char *, 256> pointers;
    for (const std::string &argument : arguments) {
        pointers.push_back(argument.c_str());
    }

    llvm::BumpPtrAllocator allocator;
    auto fileSystem = llvm::vfs::getRealFileSystem();
    std::unique_ptr<DiagnosticOptions> diagnosticOptions = CreateAndPopulateDiagOpts(pointers);
    diagnosticOptions->DiagnosticSuppressionMappingsFile.clear();
    TextDiagnosticPrinter *diagnosticClient = new TextDiagnosticPrinter(llvm::errs(), *diagnosticOptions);
    diagnosticClient->setPrefix("tonic");
    DiagnosticsEngine diagnostics(DiagnosticIDs::create(), *diagnosticOptions, diagnosticClient);
    ProcessWarningOptions(diagnostics, *diagnosticOptions, *fileSystem, false);

    Driver driver(self, "x86_64-unknown-unknown", diagnostics, "tonic", fileSystem);
    driver.setTargetAndMode(ToolChain::getTargetAndModeFromProgramName(pointers[0]));
    llvm::CrashRecoveryContext::Enable(true);

    std::unique_ptr<Compilation> compilation(driver.BuildCompilation(pointers));
    if (!compilation || compilation->containsError()) {
        return 1;
    }

    if (compilation->getArgs().hasArg(options::OPT__HASH_HASH_HASH)) {
        llvm::SmallVector<std::pair<int, const Command *>, 4> printed;
        return driver.ExecuteCompilation(*compilation, printed);
    }

    std::unique_ptr<Command> linker;
    JobList::list_type jobs = compilation->getJobs().takeJobs();
    for (std::unique_ptr<Command> &job : jobs) {
        if (job->getCreator().isLinkJob()) {
            linker = std::move(job);
            continue;
        }
        int status = runJob(*job, self, fileSystem);
        if (status != 0) {
            compilation->CleanupFileList(compilation->getTempFiles(), true);
            return status;
        }
    }
    if (!linker) {
        return 0;
    }
    int linked = link(target, linker->getArguments());
    compilation->CleanupFileList(compilation->getTempFiles(), true);
    return linked;
}

int lldMain(int argc, char **argv) {
    std::vector<const char *> arguments(argv, argv + argc);
    return lld::lldMain(arguments, llvm::outs(), llvm::errs(), lldDrivers()).retCode;
}
