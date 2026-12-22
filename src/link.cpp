#include "link.h"

#include "lld/Common/Driver.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/Threading.h"
#include "llvm/Support/raw_ostream.h"

#include "driver.h"
#include "glibc_stubs.h"
#include "mingw_implibs.h"
#include "pieces/registry.h"

namespace {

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

void printLink(const std::string &self, LinkerFlavor flavor, const std::vector<std::string> &arguments) {
    for (const std::string &word : {self, std::string(linkerName(flavor))}) {
        llvm::errs() << ' ';
        llvm::sys::printArg(llvm::errs(), word, true);
    }
    for (const std::string &argument : arguments) {
        llvm::errs() << ' ';
        llvm::sys::printArg(llvm::errs(), argument, true);
    }
    llvm::errs() << '\n';
}

}

const char *linkerName(LinkerFlavor flavor) {
    switch (flavor) {
    case LinkerFlavor::Elf: return "ld.lld";
    case LinkerFlavor::MachO: return "ld64.lld";
    case LinkerFlavor::Coff: return "ld.lld";
    case LinkerFlavor::Wasm: return "wasm-ld";
    }
    return "ld.lld";
}

int runLinker(LinkerFlavor flavor, const std::vector<std::string> &linkerArguments) {
    std::vector<const char *> arguments;
    arguments.push_back(linkerName(flavor));
    for (const std::string &argument : linkerArguments) {
        arguments.push_back(argument.c_str());
    }
    lld::Result result = lld::lldMain(arguments, llvm::outs(), llvm::errs(), lldDrivers());
    return result.retCode;
}

int link(const LinkRequest &request, llvm::ArrayRef<const char *> linkerArguments) {
    const Target &target = request.target;
    const Sysroot &sysroot = request.sysroot;
    const std::string &self = request.self;
    const LinkOptions &options = request.options;
    std::vector<std::string> arguments;
    for (const char *argument : linkerArguments) {
        if (!isSanitizerRuntimePath(argument, request.resourceDirectory)) {
            arguments.push_back(argument);
        }
    }
    if (request.omitDebugMap) {
        arguments.push_back("-S");
    }
    if (options.relocatable) {
        if (options.verbose) {
            printLink(self, target.flavor, arguments);
        }
        return runLinker(target.flavor, arguments);
    }

    std::vector<std::string> libraries = options.importLibraries;
    std::vector<std::string> leading;
    std::vector<std::string> trailing;
    Temporary temporary;
    PieceSession session;
    session.self = self;
    session.jobs = static_cast<int>(llvm::hardware_concurrency().compute_thread_count());
    bool pic = options.shared || options.pie;

    auto resolve = [&](const std::string &name, std::string &path) -> bool {
        PieceRequest pieceRequest{name, target, pic, options.pie, options.dynamic};
        std::string error;
        if (!resolvePiece(session, sysroot, pieceRequest, path, error)) {
            llvm::errs() << error << "\n";
            return false;
        }
        return true;
    };

    std::string compilerRuntime;
    std::string compilerRuntimeError;
    PieceRequest compilerRuntimeRequest{"libcompiler_rt.a", target, pic, options.pie, options.dynamic};
    if (options.compilerRuntime &&
        !resolvePiece(session, sysroot, compilerRuntimeRequest, compilerRuntime, compilerRuntimeError) &&
        compilerRuntimeError.rfind("tonic: missing ", 0) != 0) {
        llvm::errs() << compilerRuntimeError << "\n";
        return 1;
    }

    std::vector<std::string> runtimes;
    std::vector<std::string> dynamicRuntimes;
    std::string asanLibrary;
    std::string asanThunk;
    if (request.sanitizers.ubsan) {
        runtimes.push_back("libclang_rt.ubsan_standalone.a");
    }
    if (request.sanitizers.ubsanCxx) {
        runtimes.push_back("libclang_rt.ubsan_standalone_cxx.a");
    }
    if (target.libc == Libc::Darwin) {
        if (request.sanitizers.asan) {
            dynamicRuntimes.push_back("libclang_rt.asan_osx_dynamic.dylib");
        }
        if (request.sanitizers.tsan) {
            dynamicRuntimes.push_back("libclang_rt.tsan_osx_dynamic.dylib");
        }
    } else if (target.libc == Libc::Mingw) {
        if (request.sanitizers.asan) {
            if (target.arch == Arch::Aarch64) {
                llvm::errs() << "tonic: AddressSanitizer is not supported for " << target.name << '\n';
                return 1;
            }
            std::string suffix = std::string("-") + archName(target.arch);
            if (!resolve("libclang_rt.asan_dynamic" + suffix + ".dll.a", asanLibrary) ||
                !resolve("libclang_rt.asan_dynamic_runtime_thunk" + suffix + ".a", asanThunk)) {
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
        if (request.sanitizers.asan) {
            runtimes.push_back("libclang_rt.asan_static.a");
            runtimes.push_back("libclang_rt.asan.a");
            if (request.sanitizers.cxx) {
                runtimes.push_back("libclang_rt.asan_cxx.a");
            }
        }
        if (request.sanitizers.tsan) {
            runtimes.push_back("libclang_rt.tsan.a");
            if (request.sanitizers.cxx) {
                runtimes.push_back("libclang_rt.tsan_cxx.a");
            }
        }
    }
    for (const std::string &name : runtimes) {
        std::string piece;
        if (!resolve(name, piece)) {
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
        std::string piece;
        if (!resolve(name, piece)) {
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
            std::string piece;
            if (!resolve(dependency, piece)) {
                return 1;
            }
            trailing.push_back(piece);
        }
    }

    if (options.cxx && target.libc != Libc::None) {
        std::vector<std::string> names = {"libc++abi.a", "libc++.a"};
        if (target.libc != Libc::Darwin) {
            names.push_back("libunwind.a");
        }
        for (const std::string &name : names) {
            std::string piece;
            if (!resolve(name, piece)) {
                return 1;
            }
            trailing.push_back(piece);
        }
    }
    if (options.unwinder && !options.cxx && target.libc != Libc::None && target.libc != Libc::Darwin) {
        std::string piece;
        if (!resolve("libunwind.a", piece)) {
            return 1;
        }
        trailing.push_back(piece);
    }

    switch (target.libc) {
    case Libc::None:
        break;
    case Libc::Musl: {
        if (!options.shared && options.startFiles) {
            std::string crt;
            if (!resolve(options.pie ? (options.dynamic ? "Scrt1.o" : "rcrt1.o") : "crt1.o", crt)) {
                return 1;
            }
            leading.push_back(crt);
        }
        if (!options.libc) {
            break;
        }
        if (options.dynamic) {
            std::string stub;
            if (!resolve("libc.so", stub)) {
                return 1;
            }
            trailing.push_back(stub);
        } else {
            std::string archive;
            if (!resolve(options.pie ? "libc_pic.a" : "libc.a", archive)) {
                return 1;
            }
            trailing.push_back(archive);
        }
        break;
    }
    case Libc::Glibc: {
        std::string pieces = glibcVariant(target.glibc) + "/";
        if (!options.shared && options.startFiles) {
            std::string crt;
            if (!resolve(pieces + (options.pie ? "Scrt1.o" : "crt1.o"), crt)) {
                return 1;
            }
            leading.push_back(crt);
        }
        if (!options.libc) {
            break;
        }
        if (!temporary.create()) {
            llvm::errs() << "tonic: unable to create a temporary directory\n";
            return 1;
        }
        std::vector<std::string> stubs;
        std::string error;
        if (!generateGlibcStubs(session, target, sysroot, self, temporary.directory, stubs, error)) {
            llvm::errs() << "tonic: " << error << "\n";
            return 1;
        }
        trailing.push_back("--as-needed");
        trailing.insert(trailing.end(), stubs.begin(), stubs.end());
        trailing.push_back("--no-as-needed");
        std::string nonshared;
        if (!resolve(pieces + "libc_nonshared.a", nonshared)) {
            return 1;
        }
        trailing.push_back(nonshared);
        break;
    }
    case Libc::Mingw: {
        if (options.startFiles) {
            std::string crt;
            if (!resolve(options.shared ? "dllcrt2.o" : "crt2.o", crt)) {
                return 1;
            }
            leading.push_back(crt);
        }
        if (options.libc) {
            std::string mingw;
            if (!resolve("libmingw32.a", mingw)) {
                return 1;
            }
            trailing.push_back(mingw);
        }
        break;
    }
    case Libc::Darwin:
        leading.push_back("-adhoc_codesign");
        leading.push_back("-syslibroot");
        leading.push_back(sysroot.libc + "/darwin");
        if (options.libc) {
            trailing.push_back(sysroot.libc + "/darwin/libSystem.tbd");
        }
        break;
    }

    if (!compilerRuntime.empty() && llvm::sys::fs::exists(compilerRuntime)) {
        trailing.push_back(compilerRuntime);
    }

    if (target.libc == Libc::Mingw) {
        if (temporary.directory.empty() && !temporary.create()) {
            llvm::errs() << "tonic: unable to create a temporary directory\n";
            return 1;
        }
        std::vector<std::string> names;
        for (unsigned i = 0; options.libc && i < mingwAlwaysLinkedLibraryCount; i++) {
            names.push_back(mingwAlwaysLinkedLibraries[i]);
        }
        if (!runtimes.empty()) {
            for (const char *name : {"psapi", "advapi32", "synchronization"}) {
                libraries.push_back(name);
            }
        }
        for (const std::string &name : libraries) {
            if (!llvm::is_contained(names, name)) {
                names.push_back(name);
            }
        }
        for (const std::string &name : names) {
            std::vector<std::string> paths;
            std::string error;
            if (!generateMingwImportLibrary(session, target, sysroot, self, temporary.directory, name, paths, error)) {
                llvm::errs() << "tonic: " << error << "\n";
                return 1;
            }
            trailing.insert(trailing.end(), paths.begin(), paths.end());
            for (const std::string &path : paths) {
                std::string searchDirectory = "-L" + llvm::sys::path::parent_path(path).str();
                if (!llvm::is_contained(trailing, searchDirectory)) {
                    trailing.push_back(searchDirectory);
                }
            }
        }
        trailing.push_back("-L" + temporary.directory);
    }

    arguments.insert(arguments.begin(), leading.begin(), leading.end());
    arguments.insert(arguments.end(), trailing.begin(), trailing.end());
    if (options.verbose) {
        printLink(self, target.flavor, arguments);
    }
    return runLinker(target.flavor, arguments);
}
