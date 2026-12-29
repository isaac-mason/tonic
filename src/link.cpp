#include "link.h"

#include "lld/Common/Driver.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Program.h"
#include "llvm/Support/Threading.h"
#include "llvm/Support/raw_ostream.h"

#include "android_stubs.h"
#include "bsd_stubs.h"
#include "driver.h"
#include "glibc_stubs.h"
#include "libraries.h"
#include "mingw_implibs.h"
#include "pieces/registry.h"
#include "target_names.h"

namespace {

void printLink(const std::string &self, LinkerFlavor flavor, const std::vector<std::string> &arguments, bool quote) {
    llvm::errs() << ' ';
    llvm::sys::printArg(llvm::errs(), self, true);
    llvm::errs() << ' ';
    llvm::sys::printArg(llvm::errs(), linkerName(flavor), quote);
    for (const std::string &argument : arguments) {
        llvm::errs() << ' ';
        llvm::sys::printArg(llvm::errs(), argument, quote);
    }
    llvm::errs() << '\n';
}

bool addNamedLibraries(const LinkRequest &request, std::vector<std::string> &arguments) {
    const LinkOptions &options = request.options;
    std::vector<std::string> names;
    if (request.target.libc != Libc::None) {
        if (options.cxx) {
            names.insert(names.end(), {"libc++abi.a", "libc++.a"});
        }
        if (options.unwinder && request.target.libc != Libc::Darwin) {
            names.push_back("libunwind.a");
        }
    }
    if (options.libc && request.target.libc == Libc::Musl) {
        names.push_back("libc_pic.a");
    }
    if (options.compilerRuntime) {
        names.push_back("libcompiler_rt.a");
    }
    PieceSession session;
    session.self = request.self;
    session.dryRun = request.dryRun;
    session.jobs = static_cast<int>(llvm::hardware_concurrency().compute_thread_count());
    for (const std::string &name : names) {
        std::string path;
        std::string error;
        if (!resolvePiece(session, request.sysroot, {name, request.target, true, false, false, request.runtimePlan.threadSanitizer}, path, error)) {
            llvm::errs() << error << '\n';
            return false;
        }
        arguments.push_back(path);
    }
    return true;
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

static int runLink(const LinkRequest &request, const std::vector<std::string> &arguments, const std::vector<std::string> &printed) {
    if (request.command) {
        *request.command = arguments;
        return 0;
    }
    if (request.dryRun || request.options.verbose) {
        printLink(request.self, request.target.flavor, printed, request.dryRun);
    }
    return request.dryRun ? 0 : runLinker(request.target.flavor, arguments);
}

static std::vector<std::string> nameLibraries(const Target &target, const std::vector<std::string> &arguments, const std::vector<std::string> &libraries) {
    std::vector<std::string> directories;
    std::vector<std::string> named;
    for (const std::string &argument : arguments) {
        llvm::StringRef name = llvm::sys::path::filename(argument);
        bool searchable = llvm::is_contained(libraries, argument) && name.consume_front("lib") && (name.consume_back(".a") || name.consume_back(".so"));
        if (!searchable || libraryRole(target, name) == LibraryRole::None) {
            named.push_back(argument);
            continue;
        }
        llvm::StringRef parent = llvm::sys::path::parent_path(argument);
        std::string directory = "-L" + parent.str();
        if (!parent.empty() && !llvm::is_contained(directories, directory)) {
            directories.push_back(directory);
        }
        named.push_back("-l" + name.str());
    }
    named.insert(named.begin(), directories.begin(), directories.end());
    return named;
}

int link(const LinkRequest &request, llvm::ArrayRef<const char *> linkerArguments) {
    const Target &target = request.target;
    const Sysroot &sysroot = request.sysroot;
    const std::string &self = request.self;
    const LinkOptions &options = request.options;
    std::vector<std::string> arguments(linkerArguments.begin(), linkerArguments.end());
    if (target.isDarwin) {
        auto output = llvm::find(arguments, "-o");
        if (output != arguments.end() && ++output != arguments.end()) {
            *output = llvm::sys::path::convert_to_slash(*output);
        }
    }
    if (request.omitDebugMap) {
        arguments.push_back("-S");
    }
    if (options.relocatable) {
        if (!addNamedLibraries(request, arguments)) {
            return 1;
        }
        removeRuntimes(request.runtimePlan, arguments);
        return runLink(request, arguments, arguments);
    }

    bool cxx = options.cxx;
    std::vector<std::string> libraries = options.importLibraries;
    std::vector<std::string> leading;
    std::vector<std::string> trailing;
    PieceSession session;
    session.self = self;
    session.dryRun = request.dryRun;
    session.jobs = static_cast<int>(llvm::hardware_concurrency().compute_thread_count());
    bool pic = options.shared || options.pie;

    auto resolve = [&](const std::string &name, std::string &path) -> bool {
        PieceRequest pieceRequest{name, target, pic, options.pie, options.dynamic, request.runtimePlan.threadSanitizer};
        std::string error;
        if (!resolvePiece(session, sysroot, pieceRequest, path, error)) {
            if (request.dryRun) {
                path = name;
                return true;
            }
            llvm::errs() << error << "\n";
            return false;
        }
        return true;
    };

    std::vector<std::string> pieceLibraries;
    auto addLibrary = [&](const std::string &path) {
        trailing.push_back(path);
        pieceLibraries.push_back(path);
    };

    if (target.libc == Libc::Musl) {
        for (size_t i = 0; i + 1 < arguments.size() && arguments[i] != "-o"; i++) {
            if (arguments[i] == "-dynamic-linker") {
                arguments[i + 1] = dynamicLinkerPath(target);
            }
        }
    }
    std::vector<std::string> ending;
    if (isBsd(target)) {
        for (size_t i = 0; i + 1 < arguments.size(); i++) {
            if (arguments[i] == "-m") {
                arguments[i + 1] = linkerEmulation(target);
            }
        }
        if (target.os == Os::Netbsd) {
            leading.insert(leading.end(), {"--no-rosegment", "-z", "norelro"});
        }
        if (target.os == Os::Openbsd && !options.shared && (options.startFiles || options.libc)) {
            leading.insert(leading.end(), {"-e", "__start"});
        }
    }

    std::string compilerRuntime;
    if (options.compilerRuntime && !resolve("libcompiler_rt.a", compilerRuntime)) {
        return 1;
    }

    bool looksBeside = options.sharedCxx || (options.sharedUnwinder && options.unwinder);
    auto resolveRuntime = [&](const std::string &name, std::string &path) {
        if (options.sharedCxx && name == "libc++abi.a") {
            return resolve(sharedCxxLinkFile(target), path);
        }
        if (options.sharedUnwinder && name == "libunwind.a") {
            looksBeside = true;
            return resolve(sharedUnwinderLinkFile(target), path);
        }
        return resolve(name, path);
    };
    RuntimeLink runtimes;
    if (!linkRuntimes(request.runtimePlan, target, arguments, resolveRuntime, runtimes)) {
        return 1;
    }
    cxx = cxx || (runtimes.cxxLibrary && options.cxxLibrary);
    leading.insert(leading.end(), runtimes.leading.begin(), runtimes.leading.end());
    trailing.insert(trailing.end(), runtimes.trailing.begin(), runtimes.trailing.end());

    if (!options.openMp.empty()) {
        bool switches = options.staticOpenMp && !options.staticLink;
        if (switches) {
            trailing.push_back("-Bstatic");
        }
        trailing.push_back("-l" + options.openMp);
        if (switches) {
            trailing.push_back("-Bdynamic");
        }
    }
    if (options.sharedCxx) {
        std::string piece;
        if (!resolve(sharedCxxLinkFile(target), piece)) {
            return 1;
        }
        if (target.flavor == LinkerFlavor::Elf) {
            trailing.push_back("-Bdynamic");
        }
        addLibrary(piece);
    } else if (cxx && target.libc != Libc::None) {
        for (const char *name : {"libc++abi.a", "libc++.a"}) {
            std::string piece;
            if (!resolve(name, piece)) {
                return 1;
            }
            addLibrary(piece);
        }
    }
    if (looksBeside && target.flavor != LinkerFlavor::Coff) {
        trailing.insert(trailing.end(), {"-rpath", target.isDarwin ? "@loader_path" : "$ORIGIN"});
        if (isBsd(target)) {
            trailing.insert(trailing.end(), {"-z", "origin"});
        }
    }
    if (options.unwinder && target.libc != Libc::None && target.libc != Libc::Darwin) {
        std::string piece;
        std::string archive = options.sharedUnwinder ? sharedUnwinderLinkFile(target) : "libunwind.a";
        if (!resolve(options.unwindLink == UnwindLink::Archive ? archive : std::string("libgcc_s.so"), piece)) {
            return 1;
        }
        if (options.unwindLink != UnwindLink::Archive || (options.sharedUnwinder && target.flavor == LinkerFlavor::Elf)) {
            trailing.push_back("-Bdynamic");
        }
        if (options.unwindLink == UnwindLink::AsNeeded) {
            trailing.push_back("--as-needed");
        }
        addLibrary(piece);
        if (options.unwindLink == UnwindLink::AsNeeded) {
            trailing.push_back("--no-as-needed");
        }
    }

    switch (target.libc) {
    case Libc::Bionic: {
        if (options.startFiles) {
            std::string begin, end;
            if (!resolve(options.shared ? "crtbegin_so.o" : "crtbegin_dynamic.o", begin) ||
                !resolve(options.shared ? "crtend_so.o" : "crtend_android.o", end))
                return 1;
            leading.push_back(begin);
            if (options.androidPad) {
                std::string pad;
                if (!resolve("crt_pad_segment.o", pad)) return 1;
                leading.push_back(pad);
            }
            ending.push_back(end);
        }
        // The platform maps identify objects but give no sizes for copy relocations.
        trailing.insert(trailing.end(), {"-z", "nocopyreloc"});
        if (options.libc || options.androidLibraries) {
            std::vector<std::string> stubs;
            std::string error;
            if (!generateAndroidStubs(session, target, sysroot, stubs, error)) {
                llvm::errs() << "tonic: " << error << '\n';
                return 1;
            }
            if (!session.dryRun)
                trailing.push_back("-L" + llvm::sys::path::parent_path(stubs.front()).str());
            trailing.push_back("-L" + sysroot.libc + "/bionic/empty");
        }
        if (options.libc)
            trailing.insert(trailing.end(), {"-lc", "-lm", "-ldl"});
        break;
    }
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
            trailing.push_back("-Bdynamic");
            addLibrary(stub);
        } else {
            std::string archive;
            if (!resolve(pic ? "libc_pic.a" : "libc.a", archive)) {
                return 1;
            }
            addLibrary(archive);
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
        std::vector<std::string> stubs;
        std::string error;
        if (!generateGlibcStubs(session, target, sysroot, self, "", stubs, error)) {
            llvm::errs() << "tonic: " << error << "\n";
            return 1;
        }
        trailing.push_back("-Bdynamic");
        trailing.push_back("--as-needed");
        for (const std::string &stub : stubs) {
            addLibrary(stub);
        }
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
            if (!resolve(options.shared ? "dllcrt2.o" : options.unicodeEntry ? "crt2u.o" : "crt2.o", crt)) {
                return 1;
            }
            leading.push_back(crt);
        }
        if (options.libc) {
            std::string mingw;
            if (!resolve("libmingw32.a", mingw)) {
                return 1;
            }
            addLibrary(mingw);
        }
        break;
    }
    case Libc::Freebsd:
    case Libc::Netbsd:
    case Libc::Openbsd: {
        if (options.startFiles) {
            bool freebsd = target.libc == Libc::Freebsd;
            bool openbsd = target.libc == Libc::Openbsd;
            bool position = options.shared || (!openbsd && options.pie);
            std::vector<std::string> first;
            if (!options.shared) {
                first.push_back(!freebsd ? "crt0.o" : options.pie ? "Scrt1.o" : "crt1.o");
            }
            if (!openbsd) {
                first.push_back("crti.o");
            }
            first.push_back(position ? "crtbeginS.o" : "crtbegin.o");
            std::vector<std::string> last;
            last.push_back(position && target.libc != Libc::Netbsd ? "crtendS.o" : "crtend.o");
            if (!openbsd) {
                last.push_back("crtn.o");
            }
            for (const std::string &name : first) {
                std::string crt;
                if (!resolve(name, crt)) {
                    return 1;
                }
                leading.push_back(crt);
            }
            for (const std::string &name : last) {
                std::string crt;
                if (!resolve(name, crt)) {
                    return 1;
                }
                ending.push_back(crt);
            }
        }
        if (!options.libc) {
            break;
        }
        std::vector<std::string> stubs;
        std::string error;
        if (!generateBsdStubs(session, target, sysroot, self, stubs, error)) {
            llvm::errs() << "tonic: " << error << "\n";
            return 1;
        }
        trailing.push_back("-Bdynamic");
        trailing.push_back("--as-needed");
        for (const std::string &stub : stubs) {
            addLibrary(stub);
        }
        trailing.push_back("--no-as-needed");
        break;
    }
    case Libc::Darwin:
        leading.push_back("-adhoc_codesign");
        if (request.sdk.empty()) {
            leading.push_back("-syslibroot");
            leading.push_back(sysroot.libc + "/darwin");
        }
        if (options.libc) {
            trailing.push_back(request.sdk.empty() ? sysroot.libc + "/darwin/libSystem.tbd" : "-lSystem");
        }
        break;
    }

    if (options.libc && (target.libc == Libc::Musl || target.libc == Libc::Glibc)) {
        trailing.push_back("-L" + sysroot.libc + (target.libc == Libc::Musl ? "/musl/empty" : "/glibc/empty"));
    }

    if (!compilerRuntime.empty()) {
        addLibrary(compilerRuntime);
    }

    if (target.libc == Libc::Mingw) {
        std::vector<std::string> names;
        for (unsigned i = 0; options.libc && i < mingwAlwaysLinkedLibraryCount; i++) {
            llvm::StringRef name = mingwAlwaysLinkedLibraries[i];
            if (!options.windowsApp || name.starts_with("api-ms-win-crt-")) {
                names.push_back(name.str());
            }
        }
        if (!request.runtimePlan.inputs.empty()) {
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
            if (!generateMingwImportLibrary(session, target, sysroot, self, "", name, paths, error)) {
                llvm::errs() << "tonic: " << error << "\n";
                return 1;
            }
            trailing.insert(trailing.end(), paths.begin(), paths.end());
            for (const std::string &path : paths) {
                std::string searchDirectory = "-L" + llvm::sys::path::parent_path(path).str();
                if (!request.dryRun && !llvm::is_contained(trailing, searchDirectory)) {
                    trailing.push_back(searchDirectory);
                }
            }
        }
    }

    trailing.insert(trailing.end(), ending.begin(), ending.end());

    arguments.insert(arguments.begin(), leading.begin(), leading.end());
    arguments.insert(arguments.end(), trailing.begin(), trailing.end());
    return runLink(request, arguments, request.dryRun ? arguments : nameLibraries(target, arguments, pieceLibraries));
}
