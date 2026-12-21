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
#include "clang/Driver/SanitizerArgs.h"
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
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/CrashRecoveryContext.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Process.h"
#include "llvm/Support/Signals.h"
#include "llvm/Support/StringSaver.h"
#include "llvm/Support/TargetSelect.h"
#include "llvm/Support/Threading.h"
#include "llvm/Support/VirtualFileSystem.h"
#include "llvm/Support/VirtualOutputBackend.h"
#include "llvm/Support/VirtualOutputFile.h"
#include "llvm/Support/raw_ostream.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/TargetParser/Triple.h"
#ifdef _WIN32
#include "llvm/Support/Windows/WindowsSupport.h"
#endif
#include "glibc_stubs.h"
#include "pieces/musl.h"
#include "mingw_implibs.h"
#include "rc/preprocess.h"
#include "sysroot.h"
#include "target.h"

#include <stdlib.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <sstream>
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
    };
    for (const char *variable : variables) {
#ifdef _WIN32
        _putenv_s(variable, "");
#else
        unsetenv(variable);
#endif
    }
}

#ifdef _WIN32
// Git Bash can pass a short name for just one component of the working
// directory. Expand it as LLVM does in DTLTOInputFiles.cpp, but keep the
// spelling from argv in the map. Later user-provided maps take precedence.
void addWorkingDirectoryAliases(std::vector<std::string> &arguments,
                                llvm::StringRef workingDirectory,
                                const std::vector<std::string> &inputs) {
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
#endif

bool isCxxSource(const std::string &argument) {
    size_t dot = argument.rfind('.');
    if (argument.empty() || argument[0] == '-' || dot == std::string::npos) {
        return false;
    }
    std::string extension = argument.substr(dot + 1);
    for (const char *candidate : {"cc", "cpp", "cxx", "c++", "C", "CPP", "cp", "ii", "cppm", "ixx"}) {
        if (extension == candidate) return true;
    }
    return false;
}

bool usesCxx(const std::vector<std::string> &arguments) {
    for (size_t i = 0; i < arguments.size(); i++) {
        const std::string &argument = arguments[i];
        if (isCxxSource(argument)) return true;
        if (argument == "-x" && i + 1 < arguments.size() && arguments[i + 1].compare(0, 3, "c++") == 0) return true;
        if (argument.compare(0, 4, "-xc+") == 0) return true;
    }
    return false;
}

bool isCxxLibraryName(const std::string &name) {
    return name == "c++" || name == "stdc++" || name == "c++abi" || name == "unwind";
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

int runLld(LinkerFlavor flavor, const std::vector<std::string> &linkerArguments) {
    std::vector<const char *> arguments;
    arguments.push_back(flavorProgramName(flavor));
    for (const std::string &argument : linkerArguments) {
        arguments.push_back(argument.c_str());
    }
    lld::Result result = lld::lldMain(arguments, llvm::outs(), llvm::errs(), lldDrivers());
    return result.retCode;
}

bool equalsIgnoringCase(const std::string &a, const char *b) {
    return llvm::StringRef(a).equals_insensitive(b);
}

bool isLibcLibraryName(const Target &target, const std::string &name) {
    bool ignoreCase = target.isDarwin || target.isWindows;
    auto is = [&](const char *candidate) {
        return ignoreCase ? equalsIgnoringCase(name, candidate) : name == candidate;
    };
    if (is("c")) {
        return true;
    }
    if (target.libc == Libc::Mingw) {
        static const char *const names[] = {"adsiid", "amstrmid", "bits", "delayimp", "dloadhelper", "dmoguids", "dxerr8", "dxerr9", "dxguid", "ksguid", "largeint", "m", "mfuuid", "mingw32", "mingwex", "mingwthrd", "moldname", "msvcrt-os", "portabledeviceguids", "pthread", "strmiids", "uuid", "wbemuuid", "wiaguid", "winpthread", "wmcodecdspuuid"};
        for (const char *candidate : names) {
            if (is(candidate)) return true;
        }
        return false;
    }
    if (target.libc == Libc::Glibc || target.libc == Libc::Musl) {
        static const char *const names[] = {"m", "rt", "pthread", "util", "resolv", "dl"};
        for (const char *candidate : names) {
            if (is(candidate)) return true;
        }
    }
    if (target.libc == Libc::Musl && (is("crypt") || is("xnet"))) {
        return true;
    }
    if (target.libc == Libc::Darwin) {
        static const char *const names[] = {"System", "dbm", "dl", "info", "m", "poll", "proc", "pthread", "rpcsvc", "mx"};
        for (const char *candidate : names) {
            if (is(candidate)) return true;
        }
    }
    return false;
}

struct LinkRequest {
    bool shared = false;
    bool relocatable = false;
    bool pie = false;
};

bool requestsInterposingSanitizer(const std::string &argument) {
    const std::string prefix = "-fsanitize=";
    if (argument.rfind(prefix, 0) != 0) {
        return false;
    }
    std::stringstream names(argument.substr(prefix.size()));
    std::string name;
    while (std::getline(names, name, ',')) {
        if (name == "address" || name == "thread") {
            return true;
        }
    }
    return false;
}

bool requestsUndefinedSanitizer(const std::string &argument) {
    const std::string prefix = "-fsanitize=";
    if (argument.rfind(prefix, 0) != 0) {
        return false;
    }
    std::stringstream names(argument.substr(prefix.size()));
    std::string name;
    while (std::getline(names, name, ',')) {
        if (name == "undefined") {
            return true;
        }
    }
    return false;
}

LinkRequest inspectLink(const std::vector<std::string> &arguments) {
    LinkRequest request;
    for (const std::string &argument : arguments) {
        if (argument == "-shared" || argument == "--shared" || argument == "-dll" || argument == "--dll" || argument == "-dylib" || argument == "-bundle") request.shared = true;
        if (argument == "-r" || argument == "--relocatable") request.relocatable = true;
        if (argument == "-pie" || argument == "--pie") request.pie = true;
    }
    return request;
}

bool exists(const std::string &path) {
    return llvm::sys::fs::exists(path);
}

struct Temporary {
    std::string directory;

    bool create() {
        llvm::SmallString<128> path;
        if (llvm::sys::fs::createUniqueDirectory("tonic", path)) {
            return false;
        }
        directory = std::string(path);
        return true;
    }

    ~Temporary() {
        if (!directory.empty()) {
            llvm::sys::fs::remove_directories(directory);
        }
    }
};

std::string pieceIn(const std::string &directory, const char *name) {
    return directory + "/" + name;
}

bool requirePiece(const std::string &path) {
    if (exists(path)) {
        return true;
    }
    llvm::errs() << "tonic: missing " << path << "\n";
    return false;
}

struct SanitizerRuntimes {
    bool ubsan = false;
    bool ubsanCxx = false;
    bool asan = false;
    bool tsan = false;
    bool cxx = false;
};

bool linksTemporaryObject(const Compilation &compilation, llvm::ArrayRef<const char *> linkerArguments) {
    for (const char *argument : linkerArguments) {
        for (const char *temporary : compilation.getTempFiles()) {
            if (llvm::StringRef(argument) == temporary) {
                return true;
            }
        }
    }
    return false;
}

bool isSanitizerRuntimePath(llvm::StringRef argument, llvm::StringRef resourceDirectory) {
    namespace path = llvm::sys::path;
    if (!path::filename(argument).starts_with("libclang_rt.")) return false;

    auto component = path::begin(argument);
    auto end = path::end(argument);
    for (auto dir = path::begin(resourceDirectory); dir != path::end(resourceDirectory); ++dir) {
        if (component == end || *component != *dir) return false;
        ++component;
    }
    return component != end && *component == "lib";
}

int link(const Target &target, const Sysroot &sysroot, const std::string &self, bool dynamic, bool cxx, const SanitizerRuntimes &sanitizers, const std::string &resourceDirectory, bool temporaryObjects, llvm::ArrayRef<const char *> linkerArguments) {
    std::vector<std::string> arguments;
    for (const char *argument : linkerArguments) {
        if (!isSanitizerRuntimePath(argument, resourceDirectory)) {
            arguments.push_back(argument);
        }
    }
    if (temporaryObjects && target.flavor == LinkerFlavor::MachO) {
        arguments.push_back("-S");
    }
    LinkRequest request = inspectLink(arguments);
    if (request.relocatable) {
        return runLld(target.flavor, arguments);
    }

    std::vector<std::string> libraries;
    std::vector<std::string> kept;
    for (size_t i = 0; i < arguments.size(); i++) {
        const std::string &argument = arguments[i];
        std::string name;
        bool consumed = false;
        if (argument.size() > 2 && argument.compare(0, 2, "-l") == 0) {
            name = argument.substr(2);
        } else if (argument == "-l" && i + 1 < arguments.size()) {
            name = arguments[i + 1];
            consumed = true;
        }
        if (!name.empty() && isCxxLibraryName(name)) {
            cxx = true;
            i += consumed ? 1 : 0;
            continue;
        }
        if (!name.empty() && isLibcLibraryName(target, name)) {
            i += consumed ? 1 : 0;
            continue;
        }
        if (!name.empty() && target.libc == Libc::Mingw && mingwImportLibraryAvailable(target, sysroot, name)) {
            if (std::find(libraries.begin(), libraries.end(), name) == libraries.end()) {
                libraries.push_back(name);
            }
            i += consumed ? 1 : 0;
            continue;
        }
        kept.push_back(argument);
    }
    arguments = kept;

    std::vector<std::string> leading;
    std::vector<std::string> trailing;
    Temporary temporary;
    CacheEntry muslLibc;

    std::string compilerRuntime = pieceIn(sysroot.pieces, "libcompiler_rt.a");

    std::vector<std::string> runtimes;
    std::vector<std::string> dynamicRuntimes;
    std::string asanLibrary;
    std::string asanThunk;
    if (sanitizers.ubsan) {
        runtimes.push_back("libclang_rt.ubsan_standalone.a");
    }
    if (sanitizers.ubsanCxx) {
        runtimes.push_back("libclang_rt.ubsan_standalone_cxx.a");
    }
    if (target.libc == Libc::Darwin) {
        if (sanitizers.asan) {
            dynamicRuntimes.push_back("libclang_rt.asan_osx_dynamic.dylib");
        }
        if (sanitizers.tsan) {
            dynamicRuntimes.push_back("libclang_rt.tsan_osx_dynamic.dylib");
        }
    } else if (target.libc == Libc::Mingw) {
        if (sanitizers.asan) {
            if (target.arch == Arch::Aarch64) {
                llvm::errs() << "tonic: AddressSanitizer is not supported for " << target.name << '\n';
                return 1;
            }
            std::string suffix = std::string("-") + archName(target.arch);
            asanLibrary = pieceIn(sysroot.pieces, ("libclang_rt.asan_dynamic" + suffix + ".dll.a").c_str());
            asanThunk = pieceIn(sysroot.pieces, ("libclang_rt.asan_dynamic_runtime_thunk" + suffix + ".a").c_str());
            if (!requirePiece(asanLibrary) || !requirePiece(asanThunk)) {
                return 1;
            }
            leading.push_back(asanLibrary);
            trailing.push_back("--require-defined");
            trailing.push_back("__asan_seh_interceptor");
            trailing.push_back("--whole-archive");
            trailing.push_back(asanThunk);
            trailing.push_back("--no-whole-archive");
        }
    } else {
        if (sanitizers.asan) {
            runtimes.push_back("libclang_rt.asan_static.a");
            runtimes.push_back("libclang_rt.asan.a");
            if (sanitizers.cxx) {
                runtimes.push_back("libclang_rt.asan_cxx.a");
            }
        }
        if (sanitizers.tsan) {
            runtimes.push_back("libclang_rt.tsan.a");
            if (sanitizers.cxx) {
                runtimes.push_back("libclang_rt.tsan_cxx.a");
            }
        }
    }
    for (const std::string &name : runtimes) {
        std::string piece = pieceIn(sysroot.pieces, name.c_str());
        if (!requirePiece(piece)) {
            return 1;
        }
        std::string wholeArchive = target.flavor == LinkerFlavor::MachO ? "-force_load" : "--whole-archive";
        trailing.push_back(wholeArchive);
        trailing.push_back(piece);
        if (target.flavor != LinkerFlavor::MachO) {
            trailing.push_back("--no-whole-archive");
        }
    }
    for (const std::string &name : dynamicRuntimes) {
        std::string piece = pieceIn(sysroot.pieces, name.c_str());
        if (!requirePiece(piece)) {
            return 1;
        }
        trailing.push_back(piece);
        trailing.push_back("-rpath");
        trailing.push_back("@executable_path");
    }
    if (!runtimes.empty()) {
        const char *dependency = nullptr;
        if (target.libc == Libc::Musl || target.libc == Libc::Glibc) {
            dependency = "libunwind.a";
        } else if (target.libc == Libc::Darwin) {
            dependency = "libc++abi.a";
        }
        if (dependency) {
            std::string piece = pieceIn(sysroot.pieces, dependency);
            if (!requirePiece(piece)) {
                return 1;
            }
            trailing.push_back(piece);
        }
    }

    if (cxx && target.libc != Libc::None) {
        std::vector<std::string> names = {"libc++abi.a", "libc++.a"};
        if (target.libc != Libc::Darwin) {
            names.push_back("libunwind.a");
        }
        for (const std::string &name : names) {
            std::string piece = pieceIn(sysroot.pieces, name.c_str());
            if (!requirePiece(piece)) {
                return 1;
            }
            trailing.push_back(piece);
        }
    }

    switch (target.libc) {
    case Libc::None:
        break;
    case Libc::Musl: {
        bool linkDynamically = dynamic || request.shared;
        if (!request.shared) {
            std::string crt = pieceIn(sysroot.pieces, request.pie ? (linkDynamically ? "Scrt1.o" : "rcrt1.o") : "crt1.o");
            if (!requirePiece(crt)) {
                return 1;
            }
            leading.push_back(crt);
        }
        if (linkDynamically) {
            std::string stub = pieceIn(sysroot.pieces, "libc.so");
            if (!requirePiece(stub)) {
                return 1;
            }
            trailing.push_back(stub);
        } else if (target.name == "x86_64-linux-musl" && !request.pie) {
            Cache cache;
            std::string error;
            bool opened = cache.open("", error);
            if (!opened ||
                !muslStaticLibc(cache, sysroot, target, self,
                                static_cast<int>(llvm::hardware_concurrency().compute_thread_count()), muslLibc,
                                error)) {
                llvm::errs() << "tonic: " << target.name << ": failed to build libc.a: " << error << "\n";
                return 1;
            }
            trailing.push_back(muslLibc.path("libc.a"));
        } else {
            std::string archive = pieceIn(sysroot.pieces, request.pie ? "libc_pic.a" : "libc.a");
            if (!requirePiece(archive)) {
                return 1;
            }
            trailing.push_back(archive);
        }
        break;
    }
    case Libc::Glibc: {
        std::string pieces = sysroot.pieces + "/" + glibcVariant(target.glibc);
        if (!request.shared) {
            std::string crt = pieceIn(pieces, request.pie ? "Scrt1.o" : "crt1.o");
            if (!requirePiece(crt)) {
                return 1;
            }
            leading.push_back(crt);
        }
        if (!temporary.create()) {
            llvm::errs() << "tonic: unable to create a temporary directory\n";
            return 1;
        }
        std::vector<std::string> stubs;
        std::string error;
        if (!generateGlibcStubs(target, sysroot, self, temporary.directory, stubs, error)) {
            llvm::errs() << "tonic: " << error << "\n";
            return 1;
        }
        trailing.push_back("--as-needed");
        trailing.insert(trailing.end(), stubs.begin(), stubs.end());
        trailing.push_back("--no-as-needed");
        std::string nonshared = pieceIn(pieces, "libc_nonshared.a");
        if (!requirePiece(nonshared)) {
            return 1;
        }
        trailing.push_back(nonshared);
        break;
    }
    case Libc::Mingw: {
        std::string crt = pieceIn(sysroot.pieces, request.shared ? "dllcrt2.o" : "crt2.o");
        std::string mingw = pieceIn(sysroot.pieces, "libmingw32.a");
        if (!requirePiece(crt) || !requirePiece(mingw)) {
            return 1;
        }
        leading.push_back(crt);
        trailing.push_back(mingw);
        break;
    }
    case Libc::Darwin:
        leading.push_back("-adhoc_codesign");
        leading.push_back("-syslibroot");
        leading.push_back(sysroot.libc + "/darwin");
        trailing.push_back(sysroot.libc + "/darwin/libSystem.tbd");
        break;
    }

    if (exists(compilerRuntime)) {
        trailing.push_back(compilerRuntime);
    }

    if (target.libc == Libc::Mingw) {
        if (temporary.directory.empty() && !temporary.create()) {
            llvm::errs() << "tonic: unable to create a temporary directory\n";
            return 1;
        }
        std::vector<std::string> names;
        for (unsigned i = 0; i < mingwAlwaysLinkedLibraryCount; i++) {
            names.push_back(mingwAlwaysLinkedLibraries[i]);
        }
        if (!runtimes.empty()) {
            for (const char *name : {"psapi", "advapi32", "synchronization"}) {
                libraries.push_back(name);
            }
        }
        for (const std::string &name : libraries) {
            if (std::find(names.begin(), names.end(), name) == names.end()) {
                names.push_back(name);
            }
        }
        for (const std::string &name : names) {
            std::vector<std::string> paths;
            std::string error;
            if (!generateMingwImportLibrary(target, sysroot, self, temporary.directory, name, paths, error)) {
                llvm::errs() << "tonic: " << error << "\n";
                return 1;
            }
            trailing.insert(trailing.end(), paths.begin(), paths.end());
        }
        trailing.push_back("-L" + temporary.directory);
    }

    auto output = std::find(arguments.begin(), arguments.end(), "-o");
    size_t insertAt = output == arguments.end() ? 0 : static_cast<size_t>(output - arguments.begin()) + 2;
    if (insertAt > arguments.size()) {
        insertAt = arguments.size();
    }
    arguments.insert(arguments.begin() + insertAt, leading.begin(), leading.end());
    arguments.insert(arguments.end(), trailing.begin(), trailing.end());
    return runLld(target.flavor, arguments);
}

}

int runLinker(LinkerFlavor flavor, const std::vector<std::string> &arguments) {
    return runLld(flavor, arguments);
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

    std::vector<size_t> responseLineEnds;
    std::vector<std::string> userArguments;
    std::string targetName;
    bool dynamic = false;
    bool undefinedSanitizer = false;
    bool standardIncludes = true;
    bool libcIncludes = true;
    bool cxxIncludes = true;
    for (size_t i = 1; i < expanded.size(); i++) {
        if (!expanded[i]) {
            // In clang-cl mode a newline ends the /link argument list.
            responseLineEnds.push_back(userArguments.size());
            userArguments.emplace_back();
            continue;
        }
        std::string argument = expanded[i];
        if (argument == "-target" && i + 1 < expanded.size() && expanded[i + 1]) {
            targetName = expanded[++i];
        } else if (argument.rfind("--target=", 0) == 0) {
            targetName = argument.substr(9);
        } else if (argument == "-dynamic") {
            dynamic = true;
        } else {
            if (requestsInterposingSanitizer(argument)) {
                dynamic = true;
            }
            if (requestsUndefinedSanitizer(argument)) {
                undefinedSanitizer = true;
            }
            if (argument == "-nostdinc") {
                standardIncludes = false;
            } else if (argument == "-nostdlibinc") {
                libcIncludes = false;
            } else if (argument == "-nostdinc++") {
                cxxIncludes = false;
            }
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

    Sysroot sysroot = locateSysroot(self, target);
    bool cxx = cpp || usesCxx(userArguments);

    llvm::SmallString<256> workingDirectory;
    llvm::sys::fs::current_path(workingDirectory);

    std::vector<std::string> arguments;
    arguments.push_back(program);
    arguments.push_back("--no-default-config");
    arguments.push_back("-target");
    arguments.push_back(target.clangTriple);
    arguments.push_back("-nostdinc");
    if (standardIncludes) {
        if (cxx && cxxIncludes && target.libc != Libc::None) {
            arguments.push_back("-isystem");
            arguments.push_back(sysroot.cxxHeaders);
            arguments.push_back("-isystem");
            arguments.push_back(sysroot.cxxabiHeaders);
            for (const std::string &define : cxxDefines(target)) {
                arguments.push_back(define);
            }
        }
        arguments.push_back("-isystem");
        arguments.push_back(sysroot.builtinHeaders);
        if (libcIncludes) {
            for (const std::string &directory : libcIncludeDirectories(sysroot, target)) {
                arguments.push_back("-isystem");
                arguments.push_back(directory);
            }
            for (const std::string &define : libcDefines(target)) {
                arguments.push_back(define);
            }
        }
    }
    arguments.push_back("-Qunused-arguments");
    if (target.os == Os::Linux) {
        arguments.push_back("--gcc-toolchain=" + sysroot.library);
    }
    arguments.push_back("-no-canonical-prefixes");
    arguments.push_back("-fdebug-prefix-map=" + std::string(workingDirectory) + "=.");
#ifdef _WIN32
    addWorkingDirectoryAliases(arguments, workingDirectory, userArguments);
#endif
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
    if (!stopsBeforeLinking(userArguments)) {
        arguments.push_back("-fuse-ld=lld");
        arguments.push_back("--ld-path=" + self);
        if (target.isWindows) {
            arguments.push_back("-Wl,--no-insert-timestamp");
        }
        arguments.push_back("-nostdlib");
        if (target.flavor == LinkerFlavor::Elf) {
            bool sharedOrPie = false;
            for (const std::string &argument : userArguments) {
                if (argument == "-shared" || argument == "-pie" || argument == "-static-pie") sharedOrPie = true;
            }
            bool staticLink = target.libc != Libc::Glibc && !dynamic;
            if (staticLink) {
                for (std::string &argument : userArguments) {
                    if (argument == "-pie") argument = "-static-pie";
                }
            }
            if (staticLink && !sharedOrPie) {
                arguments.push_back("-static");
            }
            if (!sharedOrPie) {
                arguments.push_back("-no-pie");
            }
        }
        if (target.flavor == LinkerFlavor::Wasm) {
            arguments.push_back("-Wl,--no-entry");
        }
    }
    if (undefinedSanitizer) {
        arguments.push_back("-fno-sanitize-recover=all");
    }
    arguments.insert(arguments.end(), userArguments.begin(), userArguments.end());

    llvm::SmallVector<const char *, 256> pointers;
    for (const std::string &argument : arguments) {
        pointers.push_back(argument.c_str());
    }

    for (size_t index : responseLineEnds) {
        pointers[arguments.size() - userArguments.size() + index] = nullptr;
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
    if (!compilation || compilation->containsError()) {
        return 1;
    }

    SanitizerRuntimes sanitizers;
    {
        SanitizerArgs sanitizerArgs = compilation->getDefaultToolChain().getSanitizerArgs(compilation->getArgs());
        sanitizers.ubsan = sanitizerArgs.needsUbsanRt();
        sanitizers.ubsanCxx = sanitizerArgs.needsUbsanCXXRt();
        sanitizers.asan = sanitizerArgs.needsAsanRt();
        sanitizers.tsan = sanitizerArgs.needsTsanRt();
        sanitizers.cxx = sanitizerArgs.linkCXXRuntimes();
    }

    if (compilation->getArgs().hasArg(options::OPT__HASH_HASH_HASH)) {
        llvm::SmallVector<std::pair<int, const Command *>, 4> printed;
        return driver.ExecuteCompilation(*compilation, printed);
    }
    if (diagnostics.hasErrorOccurred()) {
        compilation->CleanupFileList(compilation->getTempFiles(), true);
        return 1;
    }

    std::unique_ptr<Command> linker;
    JobList::list_type jobs = compilation->getJobs().takeJobs();
    for (std::unique_ptr<Command> &job : jobs) {
        if (job->getCreator().isLinkJob()) {
            linker = std::move(job);
            continue;
        }
        if (job->getCreator().isDsymutilJob()) {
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
    int linked = link(target, sysroot, self, dynamic, cxx, sanitizers, driver.ResourceDir, linksTemporaryObject(*compilation, linker->getArguments()), linker->getArguments());
    compilation->CleanupFileList(compilation->getTempFiles(), true);
    return linked;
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
