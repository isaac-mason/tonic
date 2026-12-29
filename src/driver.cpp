#include "driver.h"

#include "clang/Basic/Diagnostic.h"
#include "clang/Basic/DiagnosticOptions.h"
#include "clang/Basic/IdentifierTable.h"
#include "clang/Basic/SourceManager.h"
#include "clang/Basic/Stack.h"
#include "clang/Config/config.h"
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
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/BuryPointer.h"
#include "llvm/Support/CrashRecoveryContext.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/PrettyStackTrace.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/Signals.h"
#include "llvm/Support/StringSaver.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/Timer.h"
#include "llvm/Support/VirtualFileSystem.h"
#include "llvm/Support/VirtualOutputBackend.h"
#include "llvm/Support/VirtualOutputFile.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/TargetParser/Triple.h"
#include "bsd_stubs.h"
#include "builtin_job.h"
#include "command_line.h"
#include "compile_database.h"
#include "glibc_stubs.h"
#include "glibc_symbols.h"
#include "link.h"
#include "macos_jobs.h"
#include "pieces/registry.h"
#include "rc/preprocess.h"
#include "runtimes.h"
#include "sysroot.h"
#include "target.h"
#include "target_flags.h"
#include "target_names.h"
#include "windows_paths.h"

#include <signal.h>
#include <stdlib.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <utility>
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

bool isCrash(int status) {
#ifdef _WIN32
    return status < 0 || status == 70 || status == 3;
#else
    return status < 0 || status == 70 || status > 128;
#endif
}

void raiseCrash(int status) {
#ifndef _WIN32
    if (status == -2 || (status > 128 && status != 255)) {
        llvm::sys::unregisterHandlers();
        raise(status == -2 ? SIGABRT : status - 128);
    }
#endif
}

void runCompilersInside(Compilation &compilation, const std::string &self, bool inside) {
    for (Command &job : compilation.getJobs()) {
        if (self == job.getExecutable() && !job.getArguments().empty() && llvm::StringRef(job.getArguments().front()).starts_with("-cc1")) {
            job.InProcess = inside;
        }
    }
}

void clearVariable(const char *variable) {
#ifdef _WIN32
    _putenv_s(variable, "");
#else
    unsetenv(variable);
#endif
}

bool assemblesOnly(const CommandLine &line) {
    llvm::StringRef language = line.parsed.getLastArgValue(options::OPT_x);
    if (!language.empty() && language != "none") {
        return language.starts_with("assembler");
    }
    bool found = false;
    for (const llvm::opt::Arg *argument : line.parsed.filtered(options::OPT_INPUT)) {
        llvm::StringRef extension = llvm::sys::path::extension(argument->getValue());
        types::ID type = extension.empty() ? types::TY_INVALID : types::lookupTypeForExtension(extension.drop_front());
        if (type == types::TY_Asm || type == types::TY_PP_Asm) {
            found = true;
        } else if (type != types::TY_INVALID && types::getPreprocessedType(type) != types::TY_INVALID) {
            return false;
        }
    }
    return found;
}

std::vector<std::string> targetArguments(const CommandLine &line, const Target &target) {
    std::vector<std::string> flags = targetFlags(target, assemblesOnly(line));
    bool choosesCpu = line.parsed.hasArg(options::OPT_mcpu_EQ);
    ArchFamily family = archFamily(target.arch);
    llvm::erase_if(flags, [&](const std::string &flag) {
        llvm::StringRef text(flag);
        return (family == ArchFamily::Riscv && choosesCpu && text.starts_with("-march=")) ||
               (family == ArchFamily::Arm && (choosesCpu || line.parsed.hasArg(options::OPT_march_EQ)) &&
                (text.starts_with("-mfpu=") || text.starts_with("-march=")));
    });
    return flags;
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

std::vector<std::string> systemHeaderArguments(const CommandLine &line, const Target &target, const Sysroot &sysroot, bool cxx) {
    SystemHeaders headers = systemHeaders(line, target);
    std::vector<std::string> added;
    auto addDirectory = [&](const std::string &directory, const char *option = "-internal-isystem") {
        added.push_back(option);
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
        // std cannot export Bionic's static inline ctype functions. Importers
        // including <cctype> must see the same declarations to avoid ambiguity.
        if (target.libc == Libc::Bionic && usesCxxModules(line)) {
            addDefines({"-D__BIONIC_CTYPE_INLINE=inline"});
        }
    }
    std::string sdk = namedSdk(line, target, SdkUse::Headers);
    if (headers.libc && !sdk.empty()) {
        addDirectory(sdk + "/usr/local/include");
    }
    if (headers.builtin) {
        addDirectory(sysroot.builtinHeaders);
        addDirectory(sysroot.library + "/llvm/compiler-rt/include");
    }
    if (headers.libc) {
        if (sdk.empty()) {
            for (const std::string &directory : libcIncludeDirectories(sysroot, target)) {
                addDirectory(directory);
            }
        } else {
            addDirectory(sdk + "/usr/include", "-internal-externc-isystem");
            for (const char *directory : {"/System/Library/Frameworks", "/System/Library/SubFrameworks", "/Library/Frameworks"}) {
                addDirectory(sdk + directory, "-internal-iframework");
            }
        }
        addDefines(libcDefines(target));
    }
    return added;
}

void addSystemHeaders(Compilation &compilation, const CommandLine &line, const Target &target, const Sysroot &sysroot, bool keepStaticMacro) {
    for (Command &job : compilation.getJobs()) {
        const llvm::opt::ArgStringList &original = job.getArguments();
        if (original.empty() || llvm::StringRef(original.front()) != "-cc1") {
            continue;
        }
        bool cxx = llvm::any_of(job.getInputInfos(), [](const InputInfo &input) { return types::isCXX(input.getType()); });
        llvm::opt::ArgStringList arguments{original.front()};
        for (const std::string &argument : systemHeaderArguments(line, target, sysroot, cxx)) {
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
    std::vector<std::string> named;
    if (target.arch == Arch::Hexagon) {
        named = line.parsed.getAllArgValues(options::OPT_L);
    }
    for (Command &job : compilation.getJobs()) {
        if (!job.getCreator().isLinkJob()) {
            continue;
        }
        llvm::opt::ArgStringList arguments = job.getArguments();
        for (llvm::StringRef directory : job.getCreator().getToolChain().getFilePaths()) {
            if (directory.empty() || llvm::is_contained(named, directory) || (!userSysroot.empty() && directory.starts_with(userSysroot))) {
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

std::optional<Driver::ReproLevel> reproducerLevel(const llvm::opt::ArgList &arguments) {
    return llvm::StringSwitch<std::optional<Driver::ReproLevel>>(arguments.getLastArgValue(options::OPT_gen_reproducer_eq, "crash"))
        .Case("off", Driver::ReproLevel::Off)
        .Case("crash", Driver::ReproLevel::OnCrash)
        .Case("error", Driver::ReproLevel::OnError)
        .Case("always", Driver::ReproLevel::Always)
        .Default(std::nullopt);
}

bool reproducesLinks(const llvm::opt::ArgList &arguments) {
    return !arguments.hasArg(options::OPT_fno_crash_diagnostics) && arguments.getLastArgValue(options::OPT_fcrash_diagnostics_EQ) == "all";
}

void addReproducerHeaders(Compilation &compilation, const CommandLine &line, const Target &target, const Sysroot &sysroot, bool keepStaticMacro) {
    std::vector<std::string> arguments = systemHeaderArguments(line, target, sysroot, hasCxxInput(line));
    if (!keepStaticMacro && !definesMacro(line, "__STATIC__")) {
        arguments.push_back("-U__STATIC__");
    }
    for (const std::string &argument : arguments) {
        compilation.getArgs().AddSeparateArg(nullptr, getDriverOptTable().getOption(options::OPT_Xclang), argument);
    }
}

int runDriver(const char *argv0, int argc, char **argv, bool cpp, std::vector<std::string> *command);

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
    return runDriver(argv0, argc, argv, cpp, nullptr);
}

int driverCommand(const char *argv0, int argc, char **argv, bool cpp, std::vector<std::string> &command) {
    return runDriver(argv0, argc, argv, cpp, &command);
}

namespace {

std::vector<std::string> siblingFolders(llvm::StringRef folder, const std::vector<std::string> &inputs) {
    auto comparable = [](llvm::StringRef path) {
        std::string text = path.str();
        if (llvm::sys::path::is_style_windows(llvm::sys::path::Style::native)) {
            text = path.lower();
            std::replace(text.begin(), text.end(), '/', '\\');
        }
        return text;
    };
    std::vector<std::string> siblings;
    std::string wanted = comparable(folder);
    for (llvm::StringRef input : inputs) {
        std::string text = comparable(input);
        for (size_t start = text.find(wanted); start != std::string::npos; start = text.find(wanted, start + wanted.size())) {
            llvm::StringRef rest = input.drop_front(start + wanted.size()).take_until([](char character) {
                return character == '=' || llvm::sys::path::is_separator(character);
            });
            std::string sibling = folder.str() + rest.str();
            if (!rest.empty() && !llvm::is_contained(siblings, sibling)) {
                siblings.push_back(sibling);
            }
        }
    }
    return siblings;
}

void addDebugFolders(std::vector<std::string> &arguments, const CommandLine &line, const std::string &library) {
    if (!llvm::StringRef(library).contains('=')) {
        arguments.push_back("-fdebug-prefix-map=" + library + "/=lib/");
    }
    llvm::SmallString<256> workingDirectory;
    if (llvm::sys::fs::current_path(workingDirectory) || llvm::sys::path::root_path(workingDirectory) == workingDirectory) return;

    std::vector<std::string> assemblerMaps;
    std::vector<std::string> folders = workingDirectoryAliases(workingDirectory, line.remaining());
    folders.push_back(workingDirectory.str().str());
    for (const std::string &folder : folders) {
        if (llvm::StringRef(folder).contains('=')) continue;
        arguments.push_back("-fdebug-prefix-map=" + folder + "/=./");
        assemblerMaps.push_back(folder + "=.");
        for (const std::string &sibling : siblingFolders(folder, line.remaining())) {
            assemblerMaps.push_back(sibling + "=" + sibling);
        }
    }
    bool named = line.parsed.hasArg(options::OPT_ffile_compilation_dir_EQ, options::OPT_fdebug_compilation_dir_EQ);
    for (const llvm::opt::Arg *argument : line.parsed.filtered(options::OPT_Wa_COMMA, options::OPT_Xassembler)) {
        named = named || llvm::any_of(argument->getValues(), [](llvm::StringRef value) { return value.starts_with("-fdebug-compilation-dir"); });
    }
    if (!named) {
        arguments.insert(arguments.end(), {"-Xclangas", ("-fdebug-compilation-dir=" + workingDirectory + llvm::sys::path::get_separator()).str()});
    }
    for (const llvm::opt::Arg *argument : line.parsed.filtered(options::OPT_ffile_prefix_map_EQ, options::OPT_fdebug_prefix_map_EQ)) {
        llvm::StringRef map = argument->getValue();
        if (!map.contains('=')) continue;
        assemblerMaps.push_back(map.str());
        llvm::SmallString<256> mapped = workingDirectory;
        named = llvm::sys::path::replace_path_prefix(mapped, map.split('=').first, map.split('=').second) || named;
    }
    if (!named) {
        arguments.insert(arguments.end(), {"-Xclang", "-fdebug-compilation-dir=."});
    }
    for (const std::string &map : assemblerMaps) {
        arguments.insert(arguments.end(), {"-Xclangas", "-fdebug-prefix-map=" + map});
    }
}

int runDriver(const char *argv0, int argc, char **argv, bool cpp, std::vector<std::string> *command) {
    noteBottomOfStack();
    clearHostEnvironment();
    llvm::setBugReportMsg("PLEASE submit a bug report to " BUG_REPORT_URL " and include the crash backtrace and dumped files.\n");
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
    cpp = getDriverMode(program, llvm::ArrayRef(expanded).drop_front()) == "g++";
    if (!command && expanded.size() > 1 && expanded[1] && llvm::StringRef(expanded[1]).starts_with("-cc1")) {
        expanded[0] = self.c_str();
        return runIntegratedTool(expanded, fileSystem);
    }
    if (expanded.size() == 2 && expanded[1] && llvm::StringRef(expanded[1]) == "--version") {
        DiagnosticOptions options;
        DiagnosticsEngine diagnostics(DiagnosticIDs::create(), options, new TextDiagnosticPrinter(llvm::errs(), options));
        std::string triple = llvm::sys::getDefaultTargetTriple();
        Target host;
        std::string error;
        if (llvm::Triple(triple).isOSLinux() && parseTarget(hostTargetName(false), host, error)) {
            triple = host.clangTriple;
        }
        bool linuxHost = llvm::Triple(triple).isOSLinux();
        if (linuxHost) {
            fileSystem = llvm::makeIntrusiveRefCnt<LinuxDriverFileSystem>(fileSystem);
        }
        Driver driver(self, triple, diagnostics, "tonic", fileSystem);
        // Even --version constructs the default toolchain.
        if (linuxHost || llvm::Triple(driver.getTargetTriple()).isWindowsGNUEnvironment()) {
            driver.SysRoot = libraryDirectory(self);
        }
        std::unique_ptr<Compilation> compilation(driver.BuildCompilation({program, "--no-default-config", "--version"}));
        return !compilation || compilation->containsError();
    }

    CommandLine line = parseCommandLine(llvm::ArrayRef(expanded).drop_front(), clMode, cpp);
    bool usesHost = !line.parsed.hasArg(options::OPT_target, options::OPT_target_legacy_spelling);
    std::string targetName = takeTargetName(line);
    if (usesHost) {
        targetName = hostTargetName(true);
    }
    Target target;
    std::string error;
    if (!parseTarget(targetName, target, error) || !checkTargetOptions(line, target, error)) {
        llvm::errs() << "tonic: " << error << '\n';
        return 1;
    }

    clearVariable("IPHONEOS_DEPLOYMENT_TARGET");

    llvm::StringRef queried = line.parsed.getLastArgValue(options::OPT_print_prog_name_EQ);
    if (!queried.empty()) {
        printProgramName(self, target, queried);
        return 0;
    }

    target.hasOsVersion = target.hasOsVersion && !usesHost;
    applyMacosMinimum(line, target, usesHost);

    Sysroot sysroot = locateSysroot(self);
    bool linking = !stopsBeforeLinking(line);
    LinkOptions linkOptions;
    if (const char *reason = obstacle(target, linking)) {
        llvm::errs() << "tonic: error: " << (obstacle(target, false) ? "" : "linking for ") << target.name << " is not supported, because " << reason << '\n';
        return 1;
    }
    if ((target.libc == Libc::Glibc && !chooseGlibcVersion(sysroot.libc, target, usesHost, error)) ||
        (isBsd(target) && !checkBsdVersion(sysroot.libc, target, error)) ||
        !chooseLinker(line, self, linking, error) ||
        !resolveLinkOptions(line, target, sysroot, linking, linkOptions, error)) {
        llvm::errs() << "tonic: error: " << error << '\n';
        return 1;
    }

    llvm::StringRef library = line.parsed.getLastArgValue(options::OPT_print_file_name_EQ);
    if (library.empty() && line.parsed.hasArg(options::OPT_print_libgcc_file_name) && !line.parsed.hasArg(options::OPT_resource_dir)) {
        library = "libcompiler_rt.a";
    }
    if (library.empty() && line.parsed.hasArg(options::OPT_print_std_module_manifest_path) && !line.parsed.hasArg(options::OPT_nostdlib)) {
        library = "libc++.modules.json";
    }
    if (!library.empty() && !userProvidesFile(line, target, library)) {
        std::string path;
        if (!buildNamedLibrary(target, sysroot, self, library, path, error)) {
            llvm::errs() << error << '\n';
            return 1;
        }
        if (!path.empty()) {
            llvm::outs() << path << '\n';
            return 0;
        }
    }

    std::vector<std::string> arguments;
    arguments.push_back(program);
    if (cpp) {
        arguments.push_back("--driver-mode=g++");
    }
    arguments.push_back("--start-no-unused-arguments");
    arguments.push_back("--no-default-config");
    arguments.push_back("-target");
    arguments.push_back(target.clangTriple);
    arguments.push_back("-nostdinc");
    if (target.os == Os::Linux) {
        arguments.push_back("--gcc-toolchain=" + sysroot.library);
        arguments.push_back("--sysroot=" + sysroot.library);
    }
    if (isBsd(target)) {
        arguments.push_back("--sysroot=" + sysroot.library);
    }
    arguments.push_back("-no-canonical-prefixes");
    addDebugFolders(arguments, line, sysroot.library);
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

    for (const std::string &argument : targetArguments(line, target)) {
        arguments.push_back(argument);
    }

    if (command) {
        arguments.push_back("-resource-dir");
        arguments.push_back(sysroot.library);
        for (const std::string &argument : systemHeaderArguments(line, target, sysroot, hasCxxInput(line))) {
            arguments.push_back("-Xclang");
            arguments.push_back(argument);
        }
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
    if (command) {
        command->push_back(self);
        for (const char *argument : llvm::ArrayRef(pointers).drop_front()) {
            if (argument) {
                command->push_back(argument);
            }
        }
        return 0;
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
    driver.ResourceDir = sysroot.library;
    if (line.parsed.hasArg(options::OPT_fthinlto_distributor_EQ)) {
        driver.setPrependArg("cc");
    }
    driver.setTargetAndMode(ToolChain::getTargetAndModeFromProgramName(pointers[0]));
    auto compile = [&](llvm::SmallVectorImpl<const char *> &compiler) { return runIntegratedTool(compiler, fileSystem); };
    if (line.parsed.hasFlag(options::OPT_fintegrated_cc1, options::OPT_fno_integrated_cc1, true)) {
        driver.CC1Main = compile;
    }
    llvm::CrashRecoveryContext::Enable(true);

    std::unique_ptr<Compilation> compilation(driver.BuildCompilation(pointers));
    clearVariable("MACOSX_DEPLOYMENT_TARGET");
    if (!compilation) {
        return 1;
    }
    std::optional<Driver::ReproLevel> reproducer = reproducerLevel(compilation->getArgs());
    if (!reproducer) {
        llvm::errs() << "Unknown value for -gen-reproducer=: '" << compilation->getArgs().getLastArgValue(options::OPT_gen_reproducer_eq) << "'\n";
        return 1;
    }
    if (getenv("FORCE_CLANG_DIAGNOSTICS_CRASH")) {
        reproducer = Driver::ReproLevel::Always;
    }
    if (compilation->containsError()) {
        return 1;
    }

    if (target.isDarwin && !checkMacosArchitectures(*compilation, error)) {
        llvm::errs() << "tonic: " << error << '\n';
        compilation->CleanupFileList(compilation->getTempFiles(), true);
        return 1;
    }

    if (std::string option = unusedSharedCxx(line, linkOptions); !option.empty()) {
        diagnostics.Report(diag::warn_drv_unused_argument) << option;
    }

    addSystemHeaders(*compilation, line, target, sysroot, linkOptions.staticMacro);
    dropToolchainLibraryDirectories(*compilation, line, target);

    bool driverOnly = compilation->getArgs().hasArg(options::OPT_fdriver_only);
    bool dryRun = compilation->getArgs().hasArg(options::OPT__HASH_HASH_HASH);
    if (!dryRun) {
        writeCompileDatabase(*compilation, line, target, self);
    }
    dryRun = dryRun && !driverOnly;
    if (diagnostics.hasErrorOccurred() && !dryRun) {
        compilation->CleanupFileList(compilation->getTempFiles(), true);
        return 1;
    }

    RuntimePlan runtimePlan;
    int status = 0;
    if (!planRuntimes(*compilation, target, linkOptions.startFiles, linkOptions.defaultLibraries, linkOptions.cxx, linkOptions.staticLibgcc, runtimePlan, error)) {
        llvm::errs() << error << '\n';
        status = 1;
        if (!dryRun) {
            compilation->CleanupFileList(compilation->getTempFiles(), true);
            return status;
        }
    }

    auto runLink = [&](const Command &job, const Target &linked, bool omitDebugMap, std::vector<std::string> *built = nullptr) {
        return link({linked, locateSysroot(self), self, namedSdk(line, linked, SdkUse::Linking), linkOptions, runtimePlan, omitDebugMap, dryRun || driverOnly, built}, job.getArguments());
    };
    auto linkJob = [&](const Command &job) { return runLink(job, target.isDarwin ? linkTarget(target, job) : target, false); };
    if (dryRun) {
        for (const Command &job : compilation->getJobs()) {
            if (!runsLinker(job)) {
                job.Print(llvm::errs(), "\n", true);
            } else if (linkJob(job) != 0) {
                status = 1;
            }
        }
        compilation->CleanupFileList(compilation->getTempFiles(), true);
        return diagnostics.hasErrorOccurred() ? 1 : status;
    }

    JobPrinter printLink = [&](const Command &job) {
        if (driverOnly) {
            linkJob(job);
        }
    };
    MacosImages macosImages;
    if (target.isDarwin) {
        macosImages = replaceMacosJobs(*compilation, target, runLink, printLink);
    } else {
        for (std::unique_ptr<Command> &job : compilation->getJobs().takeJobs()) {
            bool links = runsLinker(*job);
            compilation->getJobs().addJob(links ? std::make_unique<BuiltinJob>(*job, linkJob, printLink) : std::move(job));
        }
    }
    if (driver.CC1Main && !driver.CCPrintProcessStats) {
        runCompilersInside(*compilation, self, true);
        compilation->setPostCallback([&](const Command &, int result) {
            if (isCrash(result)) {
                runCompilersInside(*compilation, self, false);
            }
        });
    }

    llvm::SmallVector<std::pair<int, const Command *>, 4> failures;
    status = driver.ExecuteCompilation(*compilation, failures);
    int crash = 0;
    const Command *failing = compilation->getJobs().empty() ? nullptr : &*compilation->getJobs().begin();
    Driver::CommandStatus outcome = Driver::CommandStatus::Ok;
    for (const auto &[result, job] : failures) {
        status = status ? status : result;
        failing = job;
        outcome = Driver::CommandStatus::Error;
        if (isCrash(result)) {
            crash = result;
            outcome = Driver::CommandStatus::Crash;
            break;
        }
    }
    if (target.isDarwin && status == 0 && !driverOnly) {
        status = finishMacosImages(*compilation, target, macosImages, runLink);
    }

    llvm::opt::ArgStringList temporaries = compilation->getTempFiles();
    if (failing && static_cast<int>(outcome) <= static_cast<int>(*reproducer)) {
        status = 1;
        if (getenv("FORCE_CLANG_DIAGNOSTICS_CRASH")) {
            llvm::errs() << llvm::getBugReportMsg();
        }
        std::unique_ptr<Command> relink;
        if (runsLinker(*failing) && reproducesLinks(compilation->getArgs())) {
            std::vector<std::string> built;
            if (runLink(*failing, target.isDarwin ? linkTarget(target, *failing) : target, false, &built) == 0) {
                llvm::opt::ArgStringList arguments{linkerName(target.flavor)};
                for (const std::string &argument : built) {
                    arguments.push_back(compilation->getArgs().MakeArgString(argument));
                }
                relink = std::make_unique<Command>(failing->getSource(), failing->getCreator(), ResponseFileSupport::None(), self.c_str(), arguments, llvm::ArrayRef<InputInfo>());
                failing = relink.get();
            } else {
                failing = nullptr;
            }
        }
        if (failing) {
            addReproducerHeaders(*compilation, line, target, sysroot, linkOptions.staticMacro);
            driver.maybeGenerateCompilationDiagnostics(outcome, *reproducer, *compilation, *failing);
        }
    }
    if (target.isDarwin) {
        removeMacosTemporaries(*compilation, temporaries);
    }
    compilation->CleanupFileList(temporaries, true);
    if (crash) {
        llvm::BuryPointer(llvm::TimerGroup::acquireTimerGlobals());
        raiseCrash(crash);
    }
#ifdef _WIN32
    status = status < 0 ? 1 : status;
#endif
    return status;
}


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
