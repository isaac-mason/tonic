#include "driver.h"

#include "clang/Basic/Diagnostic.h"
#include "clang/Basic/DiagnosticOptions.h"
#include "clang/Basic/IdentifierTable.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Basic/Stack.h"
#include "clang/Driver/Compilation.h"
#include "clang/Driver/Driver.h"
#include "clang/Driver/DriverDiagnostic.h"
#include "clang/Driver/Job.h"
#include "clang/Driver/ToolChain.h"
#include "clang/Driver/Tool.h"
#include "clang/Frontend/CompilerInstance.h"
#include "clang/Frontend/CompilerInvocation.h"
#include "clang/Frontend/TextDiagnosticPrinter.h"
#include "clang/Frontend/Utils.h"
#include "clang/FrontendTool/Utils.h"
#include "clang/Lex/LexDiagnostic.h"
#include "clang/Options/Options.h"
#include "lld/Common/Driver.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/CrashRecoveryContext.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/Signals.h"
#include "llvm/Support/StringSaver.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/VirtualFileSystem.h"
#include "llvm/Support/VirtualOutputBackend.h"
#include "llvm/Support/VirtualOutputFile.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/TargetParser/Triple.h"
#include "command_line.h"
#include "compile_database.h"
#include "glibc_stubs.h"
#include "glibc_symbols.h"
#include "link.h"
#include "macos_jobs.h"
#include "rc/preprocess.h"
#include "runtimes.h"
#include "sysroot.h"
#include "target.h"
#include "windows_paths.h"

#include <stdlib.h>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using namespace clang;
using namespace clang::driver;

extern int cc1_main(llvm::ArrayRef<const char *> Argv, const char *Argv0, void *MainAddr);
extern int cc1as_main(llvm::ArrayRef<const char *> Argv, const char *Argv0, void *MainAddr);

namespace {

// Clang looks up Linux distribution defaults through the driver's VFS.
// These files describe the build machine, even when --sysroot is set.
class LinuxDriverFileSystem final : public llvm::vfs::ProxyFileSystem {
public:
    using ProxyFileSystem::ProxyFileSystem;

    llvm::ErrorOr<std::unique_ptr<llvm::vfs::File>> openFileForRead(const llvm::Twine &path) override {
        llvm::SmallString<128> storage;
        llvm::StringRef name = path.toStringRef(storage);
        if (name == "/etc/os-release" || name == "/usr/lib/os-release" || name == "/etc/lsb-release" ||
            name == "/etc/redhat-release" || name == "/etc/debian_version" || name == "/etc/SuSE-release") {
            return std::make_error_code(std::errc::no_such_file_or_directory);
        }
        return ProxyFileSystem::openFileForRead(path);
    }

    bool exists(const llvm::Twine &path) override {
        llvm::SmallString<128> storage;
        return path.toStringRef(storage) != "/etc/gentoo-release" && ProxyFileSystem::exists(path);
    }
};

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

void clearVariable(const char *variable) {
#ifdef _WIN32
    _putenv_s(variable, "");
#else
    unsetenv(variable);
#endif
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
        "IPHONEOS_DEPLOYMENT_TARGET",
        "TVOS_DEPLOYMENT_TARGET",
        "WATCHOS_DEPLOYMENT_TARGET",
        "DRIVERKIT_DEPLOYMENT_TARGET",
        "XROS_DEPLOYMENT_TARGET",
        "CC_PRINT_OPTIONS",
        "CC_PRINT_HEADERS",
        "CC_LOG_DIAGNOSTICS",
        "LINK",
        "_LINK_",
        "LLD_VERSION",
        "SYM64_THRESHOLD",
    };
    for (const char *variable : variables) {
        clearVariable(variable);
    }
}

void addSystemHeaders(Compilation &compilation, const CommandLine &line, const Target &target, const Sysroot &sysroot, bool keepStaticMacro) {
    SystemHeaders headers = systemHeaders(line);
    for (Command &job : compilation.getJobs()) {
        const llvm::opt::ArgStringList &original = job.getArguments();
        if (original.empty() || llvm::StringRef(original.front()) != "-cc1") {
            continue;
        }
        bool cxx = llvm::any_of(job.getInputInfos(), [](const InputInfo &input) { return types::isCXX(input.getType()); });
        std::vector<std::string> added;
        auto addDirectory = [&](const std::string &directory) {
            added.push_back("-internal-isystem");
            added.push_back(directory);
        };
        auto addDefines = [&](const std::vector<std::string> &defines) {
            for (const std::string &define : defines) {
                if (!definesMacro(line, define)) {
                    added.push_back(define);
                }
            }
        };
        if (cxx && headers.cxx && target.libc != Libc::None) {
            addDirectory(sysroot.cxxHeaders);
            addDirectory(sysroot.cxxabiHeaders);
            addDefines(cxxDefines(target));
        }
        if (headers.builtin) {
            addDirectory(sysroot.builtinHeaders);
            addDirectory(sysroot.library + "/llvm/compiler-rt/include");
        }
        if (headers.libc) {
            for (const std::string &directory : libcIncludeDirectories(sysroot, target)) {
                addDirectory(directory);
            }
            addDefines(libcDefines(target));
        }

        llvm::opt::ArgStringList arguments{original.front()};
        for (const std::string &argument : added) {
            arguments.push_back(compilation.getArgs().MakeArgString(argument));
        }
        for (const char *argument : llvm::ArrayRef(original).drop_front()) {
            if (keepStaticMacro || llvm::StringRef(argument) != "-static-define") {
                arguments.push_back(argument);
            }
        }
        job.replaceArguments(std::move(arguments));
    }
}

void dropToolchainLibraryDirectories(Compilation &compilation, const CommandLine &line, const Target &target) {
    if (target.flavor == LinkerFlavor::MachO) {
        return;
    }
    llvm::StringRef userSysroot = line.parsed.getLastArgValue(options::OPT__sysroot_EQ);
    for (Command &job : compilation.getJobs()) {
        if (!job.getCreator().isLinkJob()) {
            continue;
        }
        llvm::opt::ArgStringList arguments = job.getArguments();
        for (llvm::StringRef directory : job.getCreator().getToolChain().getFilePaths()) {
            if (directory.empty() || (!userSysroot.empty() && directory.starts_with(userSysroot))) {
                continue;
            }
            for (size_t i = arguments.size(); i-- > 0;) {
                llvm::StringRef argument = arguments[i];
                if (argument.consume_front("-L") && argument == directory) {
                    arguments.erase(arguments.begin() + i);
                    break;
                }
            }
        }
        job.replaceArguments(std::move(arguments));
    }
}

void printProgramName(const std::string &self, const Target &target, llvm::StringRef query) {
    std::string name = query == "ld" ? linkerName(target.flavor) : query.str();
    llvm::SmallString<256> path(llvm::sys::path::parent_path(self));
    llvm::sys::path::append(path, name + (llvm::StringRef(self).ends_with_insensitive(".exe") ? ".exe" : ""));
    llvm::outs() << (query == "ld" || llvm::sys::fs::can_execute(path) ? path.str() : query) << '\n';
}

bool runsLinker(const Command &job) {
    return job.getCreator().isLinkJob() && llvm::sys::path::stem(job.getExecutable()) != "wasm-opt";
}

}

int runCompiler(const std::string &compiler, const std::vector<std::string> &arguments) {
    std::vector<std::string> storage = arguments;
    std::vector<char *> pointers;
    for (std::string &argument : storage) {
        pointers.push_back(argument.data());
    }
    return ccMain(compiler.c_str(), static_cast<int>(pointers.size()), pointers.data(), false);
}

int ccMain(const char *argv0, int argc, char **argv, bool cpp) {
    noteBottomOfStack();
    clearHostEnvironment();
    llvm::InitializeAllTargets();

    std::string self = executablePath(argv0);
    auto fileSystem = llvm::vfs::getRealFileSystem();
    const char *program = cpp ? "clang++" : "clang";
    llvm::SmallVector<const char *, 64> expanded{program};
    expanded.append(argv, argv + argc);
    llvm::BumpPtrAllocator responseAllocator;
    bool clMode = IsClangCL(getDriverMode(program, llvm::ArrayRef(expanded).drop_front()));
    if (auto error = expandResponseFiles(expanded, clMode, responseAllocator, fileSystem.get())) {
        llvm::errs() << "tonic: " << toString(std::move(error)) << '\n';
        return 1;
    }
    if (expanded.size() > 1 && expanded[1] && llvm::StringRef(expanded[1]).starts_with("-cc1")) {
        expanded[0] = self.c_str();
        return runIntegratedTool(expanded, fileSystem);
    }
    if (expanded.size() == 2 && expanded[1] && llvm::StringRef(expanded[1]) == "--version") {
        DiagnosticOptions options;
        DiagnosticsEngine diagnostics(DiagnosticIDs::create(), options, new TextDiagnosticPrinter(llvm::errs(), options));
        Driver driver(self, llvm::sys::getDefaultTargetTriple(), diagnostics, "tonic");
        // Even --version constructs the default toolchain.
        if (llvm::Triple(driver.getTargetTriple()).isWindowsGNUEnvironment()) {
            driver.SysRoot = libraryDirectory(self);
        }
        std::unique_ptr<Compilation> compilation(driver.BuildCompilation({program, "--no-default-config", "--version"}));
        return !compilation || compilation->containsError();
    }

    CommandLine line = parseCommandLine(llvm::ArrayRef(expanded).drop_front(), clMode, cpp);
    std::string targetName = takeTargetName(line);
    bool usesHost = targetName.empty();
    if (usesHost) {
        targetName = hostTargetName();
    }
    Target target;
    std::string error;
    if (!parseTarget(targetName, target, error)) {
        llvm::errs() << "tonic: " << error << '\n';
        return 1;
    }

    llvm::StringRef queried = line.parsed.getLastArgValue(options::OPT_print_prog_name_EQ);
    if (!queried.empty()) {
        printProgramName(self, target, queried);
        return 0;
    }

    target.hasOsVersion = target.hasOsVersion && !usesHost;
    applyMacosMinimum(line, target, usesHost);

    Sysroot sysroot = locateSysroot(self, target);
    bool linking = !stopsBeforeLinking(line);
    LinkOptions linkOptions;
    if (usesHost && target.libc == Libc::Glibc) {
        std::vector<Version> versions;
        if (!supportedGlibcVersions(sysroot.libc, target.arch, versions, error)) {
            llvm::errs() << "tonic: error: " << error << '\n';
            return 1;
        }
        if (compareVersions(target.glibc, versions.back()) > 0) {
            target.glibc = versions.back();
        }
    }
    if ((target.libc == Libc::Glibc && !checkGlibcVersion(sysroot.libc, target, error)) ||
        !chooseLinker(line, self, linking, error) ||
        !resolveLinkOptions(line, target, sysroot, linking, linkOptions, error)) {
        llvm::errs() << "tonic: error: " << error << '\n';
        return 1;
    }

    llvm::SmallString<256> workingDirectory;
    llvm::sys::fs::current_path(workingDirectory);

    std::vector<std::string> arguments;
    arguments.push_back(program);
    arguments.push_back("--start-no-unused-arguments");
    arguments.push_back("--no-default-config");
    arguments.push_back("-target");
    arguments.push_back(target.clangTriple);
    arguments.push_back("-nostdinc");
    if (target.os == Os::Linux) {
        arguments.push_back("--gcc-toolchain=" + sysroot.library);
        arguments.push_back("--sysroot=" + sysroot.library);
    }
    arguments.push_back("-no-canonical-prefixes");
    arguments.push_back("-fdebug-prefix-map=" + std::string(workingDirectory) + "=.");
    addWorkingDirectoryAliases(arguments, workingDirectory, line.remaining());
    arguments.push_back("-fdebug-prefix-map=" + sysroot.library + "=lib");
    if (target.isWindows) {
        // MinGW.cpp checks for an explicit sysroot before searching PATH for
        // GCC in both testTriple and the toolchain constructor.
        arguments.push_back("--sysroot=" + sysroot.library);
        arguments.push_back("-mno-incremental-linker-compatible");
        arguments.push_back("-fno-rtlib-defaultlib");
    }
    if (target.isDarwin) {
        arguments.push_back("-mlinker-version=1115");
    }
    if (linking) {
        arguments.push_back("-fuse-ld=lld");
        arguments.push_back("--ld-path=" + self);
        if (target.isWindows) {
            arguments.push_back("-Wl,--no-insert-timestamp");
        }
        arguments.push_back("-nostdlib");
        for (const std::string &argument : linkModeArguments(linkOptions, target)) {
            arguments.push_back(argument);
        }
        if (linkOptions.cxx || compilesCxx(line)) {
            arguments.push_back("-fsanitize-link-c++-runtime");
        }
        if (target.flavor == LinkerFlavor::Wasm) {
            arguments.push_back("-Wl,--no-entry");
            arguments.push_back("--no-wasm-opt");
        }
    }
    if (enablesSanitizer(line, "undefined")) {
        arguments.push_back("-fno-sanitize-recover=all");
    }

    arguments.push_back("--end-no-unused-arguments");

    llvm::SmallVector<const char *, 256> pointers;
    for (const std::string &argument : arguments) {
        pointers.push_back(argument.c_str());
    }

    line.drop({options::OPT_MJ, options::OPT_gen_cdb_fragment_path});
    silenceHandledOptions(line, target, linking);
    bool silent = false;
    for (const Word &word : line.words) {
        if (word.dropped) {
            continue;
        }
        if (word.silent != silent) {
            silent = word.silent;
            pointers.push_back(silent ? "--start-no-unused-arguments" : "--end-no-unused-arguments");
        }
        pointers.push_back(word.lineEnd ? nullptr : word.text.c_str());
    }

    std::unique_ptr<DiagnosticOptions> diagnosticOptions = CreateAndPopulateDiagOpts(pointers);
    diagnosticOptions->DiagnosticSuppressionMappingsFile.clear();
    TextDiagnosticPrinter *diagnosticClient = new TextDiagnosticPrinter(llvm::errs(), *diagnosticOptions);
    diagnosticClient->setPrefix("tonic");
    DiagnosticsEngine diagnostics(DiagnosticIDs::create(), *diagnosticOptions, diagnosticClient);
    ProcessWarningOptions(diagnostics, *diagnosticOptions, *fileSystem, false);

    auto driverFileSystem = fileSystem;
    if (target.os == Os::Linux) {
        driverFileSystem = llvm::makeIntrusiveRefCnt<LinuxDriverFileSystem>(fileSystem);
    }
    Driver driver(self, "x86_64-unknown-unknown", diagnostics, "tonic", driverFileSystem);
    driver.setTargetAndMode(ToolChain::getTargetAndModeFromProgramName(pointers[0]));
    llvm::CrashRecoveryContext::Enable(true);

    std::unique_ptr<Compilation> compilation(driver.BuildCompilation(pointers));
    clearVariable("MACOSX_DEPLOYMENT_TARGET");
    if (!compilation || compilation->containsError()) {
        return 1;
    }

    if (target.isDarwin && !checkMacosArchitectures(*compilation, error)) {
        llvm::errs() << "tonic: " << error << '\n';
        compilation->CleanupFileList(compilation->getTempFiles(), true);
        return 1;
    }

    addSystemHeaders(*compilation, line, target, sysroot, linkOptions.staticMacro);
    dropToolchainLibraryDirectories(*compilation, line, target);

    bool dryRun = compilation->getArgs().hasArg(options::OPT__HASH_HASH_HASH);
    if (!dryRun) {
        writeCompileDatabase(*compilation, line, target, self);
    }
    if (diagnostics.hasErrorOccurred() && !dryRun) {
        compilation->CleanupFileList(compilation->getTempFiles(), true);
        return 1;
    }

    RuntimePlan runtimePlan;
    int status = 0;
    if (!planRuntimes(*compilation, target, linkOptions.startFiles, linkOptions.defaultLibraries, runtimePlan, error)) {
        llvm::errs() << error << '\n';
        status = 1;
        if (!dryRun) {
            compilation->CleanupFileList(compilation->getTempFiles(), true);
            return status;
        }
    }

    JobList::list_type jobs = compilation->getJobs().takeJobs();
    auto runTool = [&](const Command &job) { return runJob(job, self, fileSystem); };
    auto runLink = [&](const Command &job, const Target &linked, bool omitDebugMap) {
        return link({linked, locateSysroot(self, linked), self, linkOptions, runtimePlan, omitDebugMap, dryRun}, job.getArguments());
    };
    if (dryRun) {
        for (const std::unique_ptr<Command> &job : jobs) {
            if (!runsLinker(*job)) {
                job->Print(llvm::errs(), "\n", true);
            } else if (runLink(*job, target.isDarwin ? linkTarget(target, *job) : target, false) != 0) {
                status = 1;
            }
        }
        status = diagnostics.hasErrorOccurred() ? 1 : status;
    } else if (target.isDarwin) {
        status = runMacosJobs(*compilation, target, jobs, runTool, runLink);
    } else {
        for (const std::unique_ptr<Command> &job : jobs) {
            status = runsLinker(*job) ? runLink(*job, target, false) : runTool(*job);
            if (status != 0) break;
        }
    }
    compilation->CleanupFileList(compilation->getTempFiles(), true);
    return status;
}

namespace {

const char *artifactKindName(DiagnosticsEngine::Level Level) {
    switch (Level) {
    case DiagnosticsEngine::Note: return "note";
    case DiagnosticsEngine::Remark: return "remark";
    case DiagnosticsEngine::Warning: return "warning";
    case DiagnosticsEngine::Error: return "error";
    case DiagnosticsEngine::Fatal: return "fatal error";
    case DiagnosticsEngine::Ignored: break;
    }
    return "error";
}

class PreprocessorDiagnosticConsumer final : public DiagnosticConsumer {
public:
    explicit PreprocessorDiagnosticConsumer(std::string &Errors) : Errors(Errors) {}

    void HandleDiagnostic(DiagnosticsEngine::Level Level, const Diagnostic &Info) override {
        DiagnosticConsumer::HandleDiagnostic(Level, Info);
        if (Level == DiagnosticsEngine::Ignored) return;

        SmallString<256> Message;
        if ((Info.getID() == diag::err_pp_file_not_found ||
             Info.getID() == diag::err_pp_file_not_found_angled_include_not_fatal) && Info.getNumArgs() > 0) {
            std::string Name;
            switch (Info.getArgKind(0)) {
            case DiagnosticsEngine::ak_std_string: Name = Info.getArgStdStr(0); break;
            case DiagnosticsEngine::ak_c_string: Name = Info.getArgCStr(0); break;
            case DiagnosticsEngine::ak_identifierinfo: Name = Info.getArgIdentifier(0)->getName().str(); break;
            default: break;
            }
            if (!Name.empty()) {
                Message += "'";
                Message += Name;
                Message += "' not found";
            } else {
                Info.FormatDiagnostic(Message);
            }
        } else {
            Info.FormatDiagnostic(Message);
        }
        if (Level == DiagnosticsEngine::Warning) {
            StringRef Option = Info.getDiags()->getDiagnosticIDs()->getWarningOptionForDiag(Info.getID());
            if (!Option.empty()) {
                Message += " [-W";
                Message += Option;
                StringRef Value = Info.getFlagValue();
                if (!Value.empty()) {
                    Message += "=";
                    Message += Value;
                }
                Message += "]";
            }
        }

        SourceLocation Location = Info.getLocation();
        const SourceManager *SourceMgr = nullptr;
        PresumedLoc Presumed;
        bool HasLocation = false;
        if (Location.isValid() && Info.hasSourceManager()) {
            SourceMgr = &Info.getDiags()->getSourceManager();
            Location = SourceMgr->getExpansionLoc(Location);
            Presumed = SourceMgr->getPresumedLoc(Location);
            HasLocation = !Presumed.isInvalid();
        }
        if (HasLocation) {
            Errors += rc::normalizeDiagnosticPath(Presumed.getFilename());
            Errors += ":";
            Errors += std::to_string(Presumed.getLine());
            Errors += ":";
            Errors += std::to_string(Presumed.getColumn());
            Errors += ": ";
        }
        Errors += artifactKindName(Level);
        Errors += ": ";
        Errors.append(Message.begin(), Message.end());
        Errors += "\n";
        if (!HasLocation) return;

        bool Invalid = false;
        StringRef Buffer = SourceMgr->getBufferData(SourceMgr->getFileID(Location), &Invalid);
        if (Invalid || Buffer.empty()) return;
        size_t Offset = SourceMgr->getFileOffset(Location);
        if (Offset > Buffer.size()) Offset = Buffer.size();
        size_t Start = Offset;
        while (Start > 0 && Buffer[Start - 1] != '\n') --Start;
        size_t End = Offset;
        while (End < Buffer.size() && Buffer[End] != '\n') ++End;
        StringRef Line = Buffer.slice(Start, End);
        if (!Line.empty() && Line.back() == '\r') Line = Line.drop_back();
        Errors.append(Line.data(), Line.size());
        Errors += "\n";
        for (unsigned Column = 1; Column < Presumed.getColumn(); Column++) Errors += ' ';
        Errors += "^\n";
    }

private:
    std::string &Errors;
};

class PreprocessorDependencyCollector final : public DependencyCollector {
public:
    bool needSystemDependencies() override { return true; }

    bool sawDependency(StringRef Filename, bool FromModule, bool IsSystem,
                       bool IsModuleFile, bool IsDirectModuleImport, bool IsMissing) override {
        if (IsMissing) return false;
        return DependencyCollector::sawDependency(Filename, FromModule, IsSystem,
            IsModuleFile, IsDirectModuleImport, IsMissing);
    }
};

class StringPwriteStream final : public llvm::raw_pwrite_stream {
public:
    explicit StringPwriteStream(std::string &Output) : Output(Output) { SetUnbuffered(); }

private:
    void write_impl(const char *Ptr, size_t Size) override {
        Output.append(Ptr, Size);
    }

    void pwrite_impl(const char *Ptr, size_t Size, uint64_t Offset) override {
        if (Offset + Size > Output.size()) Output.resize(static_cast<size_t>(Offset + Size));
        std::memcpy(Output.data() + Offset, Ptr, Size);
    }

    uint64_t current_pos() const override { return Output.size(); }

    std::string &Output;
};

class BufferOutputFile final : public llvm::vfs::OutputFileImpl {
public:
    explicit BufferOutputFile(std::string &Output) : Stream(Output) {}

    llvm::Error keep() override { return llvm::Error::success(); }
    llvm::Error discard() override { return llvm::Error::success(); }
    llvm::raw_pwrite_stream &getOS() override { return Stream; }

private:
    StringPwriteStream Stream;
};

class BufferOutputBackend final : public llvm::vfs::OutputBackend {
public:
    explicit BufferOutputBackend(std::string &Output) : Output(Output) {}

private:
    llvm::IntrusiveRefCntPtr<llvm::vfs::OutputBackend> cloneImpl() const override {
        return const_cast<BufferOutputBackend *>(this);
    }

    llvm::Expected<std::unique_ptr<llvm::vfs::OutputFileImpl>>
    createFileImpl(llvm::StringRef, std::optional<llvm::vfs::OutputConfig>) override {
        return std::make_unique<BufferOutputFile>(Output);
    }

    std::string &Output;
};

}

bool runClangPreprocessor(const std::vector<std::string> &arguments, std::string &output, std::string &errors, std::vector<std::string> *dependencies) {
    noteBottomOfStack();
    llvm::InitializeAllTargets();
    llvm::InitializeAllTargetMCs();
    llvm::InitializeAllAsmPrinters();
    llvm::InitializeAllAsmParsers();

    std::vector<const char *> pointers;
    pointers.reserve(arguments.size());
    for (const std::string &argument : arguments) pointers.push_back(argument.c_str());

    IntrusiveRefCntPtr<DiagnosticIDs> diagIDs = DiagnosticIDs::create();
    DiagnosticOptions argumentOptions;
    DiagnosticsEngine argumentDiagnostics(diagIDs, argumentOptions, new PreprocessorDiagnosticConsumer(errors), true);
    auto invocation = std::make_shared<CompilerInvocation>();
    if (!CompilerInvocation::CreateFromArgs(*invocation, pointers, argumentDiagnostics, "tonic")) {
        return false;
    }

    auto pchOps = std::make_shared<PCHContainerOperations>();
    auto clang = std::make_unique<CompilerInstance>(std::move(invocation), std::move(pchOps));
    auto vfs = llvm::vfs::getRealFileSystem();
    clang->createVirtualFileSystem(std::move(vfs), nullptr);
    clang->getDiagnosticOpts().ShowCarets = false;
    clang->createDiagnostics(new PreprocessorDiagnosticConsumer(errors), true);
    clang->setOutputManager(llvm::makeIntrusiveRefCnt<BufferOutputBackend>(output));
    auto collector = std::make_shared<PreprocessorDependencyCollector>();
    clang->addDependencyCollector(collector);

    bool success = ExecuteCompilerInvocation(clang.get());
    if (!success || clang->getDiagnostics().hasErrorOccurred()) return false;

    if (dependencies != nullptr) {
        llvm::ArrayRef<std::string> files = collector->getDependencies();
        dependencies->insert(dependencies->end(), files.begin(), files.end());
    }
    return true;
}

int lldMain(int argc, char **argv) {
    std::vector<const char *> arguments(argv, argv + argc);
    return lld::lldMain(arguments, llvm::outs(), llvm::errs(), lldDrivers()).retCode;
}
