#include "pieces/registry.h"

#include "clang/Basic/Version.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/Threading.h"

#include "android_stubs.h"
#include "bsd_stubs.h"
#include "glibc_stubs.h"
#include "libraries.h"
#include "mingw_implibs.h"
#include "pieces.h"
#include "pieces/common.h"
#include "sysroot.h"
#include "target.h"

std::string pieceIdentity() {
    return "tonic " + clang::getClangFullVersion() + " " + kPieceIdentity;
}

bool openPieceCache(PieceSession &session, const Sysroot &sysroot, std::string &error) {
    if (session.cacheOpened)
        return true;
    if (!session.cache.open("", error) || !session.cache.addPrefix(1, sysroot.library, error))
        return false;
    session.cacheOpened = true;
    return true;
}

bool providesPiece(const PieceRequest &request) {
    for (size_t index = 0; index < kPieceFamilyCount; ++index) {
        if (kPieceFamilies[index]->provides(request))
            return true;
    }
    return false;
}

bool resolvePiece(PieceSession &session, const Sysroot &sysroot, const PieceRequest &request, std::string &path,
                  std::string &error) {
    const PieceFamily *provider = nullptr;
    for (size_t index = 0; index < kPieceFamilyCount; ++index) {
        const PieceFamily *family = kPieceFamilies[index];
        if (!family->provides(request))
            continue;
        if (provider != nullptr) {
            error = "tonic: " + request.name + " is provided by both " + provider->name + " and " + family->name;
            return false;
        }
        provider = family;
    }
    if (provider == nullptr) {
        error = "tonic: " + request.target.name + ": nothing builds " + request.name;
        return false;
    }
    if (session.dryRun) {
        path = request.name;
        return true;
    }
    std::string key = request.name + '\0' + request.target.name + (request.pic ? "P" : "-") + (request.pie ? "E" : "-") +
                      (request.dynamic ? "D" : "-") + (request.threadSanitizer ? "T" : "-");
    if (request.target.libc == Libc::Bionic)
        key += std::to_string(request.target.androidApi);
    for (const auto &known : session.resolved) {
        if (known.first == key) {
            path = known.second;
            return true;
        }
    }
    if (!openPieceCache(session, sysroot, error)) {
        error = "tonic: " + request.target.name + ": failed to build " + request.name + ": " + error;
        return false;
    }
    PieceContext context{session.cache, sysroot, session.self, session.jobs, session};
    CacheEntry entry;
    std::string buildError;
    if (!provider->build(context, request, entry, buildError)) {
        error = "tonic: " + request.target.name + ": failed to build " + request.name + ": " + buildError;
        return false;
    }
    path = entry.path(request.name);
    entry.lock.release();
    session.entries.push_back(std::move(entry));
    session.resolved.emplace_back(std::move(key), path);
    return true;
}

bool buildNamedLibrary(const Target &target, const Sysroot &sysroot, const std::string &self, llvm::StringRef name,
                       std::string &path, std::string &error) {
    path.clear();
    if (name == "libc++.modules.json") {
        if (providesPiece(PieceRequest{"libc++.a", target, false, false, false})) {
            llvm::SmallString<256> manifest(sysroot.library);
            llvm::sys::path::append(manifest, "libcxx", name);
            path = manifest.str().str();
        }
        return true;
    }

    PieceSession session;
    session.self = self;
    session.jobs = static_cast<int>(llvm::hardware_concurrency().compute_thread_count());

    if (target.libc == Libc::Bionic && (name == "libpthread.a" || name == "librt.a")) {
        path = sysroot.libc + "/bionic/empty/" + name.str();
        return true;
    }
    std::vector<std::string> pieces = {name == "libclang_rt.builtins.a" ? "libcompiler_rt.a" : name.str()};
    if (target.libc == Libc::Glibc)
        pieces.push_back(glibcVariant(target.glibc) + "/" + name.str());
    for (const std::string &piece : pieces) {
        PieceRequest request{piece, target, false, false, false};
        if (providesPiece(request))
            return resolvePiece(session, sysroot, request, path, error);
    }

    llvm::StringRef library = name;
    bool isImportLibrary = target.libc == Libc::Mingw && library.consume_front("lib") && library.consume_back(".a") &&
                           llvm::sys::path::filename(library) == library &&
                           libraryRole(target, library) == LibraryRole::None &&
                           mingwImportLibraryAvailable(target, sysroot, library.str());
    bool android = target.libc == Libc::Bionic && name.ends_with(".so");
    if (target.libc != Libc::Glibc && !isImportLibrary && !android)
        return true;
    auto generate = [&](std::vector<std::string> &files) {
        bool generated = android ? generateAndroidStubs(session, target, sysroot, files, error)
                         : isImportLibrary
                             ? generateMingwImportLibrary(session, target, sysroot, self, "", library.str(), files, error)
                             : generateGlibcStubs(session, target, sysroot, self, "", files, error);
        if (!generated)
            error = "tonic: " + error;
        return generated;
    };
    std::vector<std::string> files;
    session.dryRun = true;
    if (!generate(files))
        return false;
    if (isImportLibrary ? files.size() != 1 : !llvm::is_contained(files, name))
        return true;
    session.dryRun = false;
    files.clear();
    if (!generate(files))
        return false;
    path = *llvm::find_if(files, [&](const std::string &file) { return isImportLibrary || fileNameOf(file) == name; });
    return true;
}

bool addSharedLink(const PieceContext &context, const Target &target, const std::vector<std::string> &flags,
                   const std::vector<std::string> &objects, SharedRuntime runtime, PieceRecipe &recipe, std::string &error) {
    PieceCommand command;
    command.arguments = {"cc", "-target", recipe.target, "-shared", "-nostdlib"};
    command.arguments.insert(command.arguments.end(), flags.begin(), flags.end());
    auto addFile = [&](const std::string &path) {
        std::string name = fileNameOf(path);
        recipe.dependencies.push_back({name, path});
        command.arguments.push_back("@" + name + "@");
    };
    auto addPieces = [&](std::initializer_list<const char *> names) {
        for (const char *name : names) {
            std::string path;
            if (!resolvePiece(context.session, context.sysroot, PieceRequest{name, target, true, false, true}, path, error))
                return false;
            addFile(path);
        }
        return true;
    };

    auto addUnwinder = [&] {
        std::string shared = sharedUnwinderLinkFile(target);
        return runtime == SharedRuntime::Unwinder || addPieces({runtime == SharedRuntime::Cxx ? shared.c_str() : "libunwind.a"});
    };
    auto addStubs = [&](const std::vector<std::string> &stubs) {
        command.arguments.push_back("-Wl,--as-needed");
        for (const std::string &stub : stubs)
            addFile(stub);
        command.arguments.push_back("-Wl,--no-as-needed");
    };

    bool mingw = target.libc == Libc::Mingw;
    if (target.libc == Libc::Bionic && !addPieces({"crtbegin_so.o"}))
        return false;
    if (mingw && !addPieces({"dllcrt2.o"}))
        return false;
    if (isBsd(target) && target.libc != Libc::Openbsd && !addPieces({"crti.o"}))
        return false;
    if (isBsd(target) && !addPieces({"crtbeginS.o"}))
        return false;
    for (const std::string &object : objects)
        command.arguments.push_back("@work@/obj/" + object);
    if (runtime == SharedRuntime::Sanitizer && !addPieces({"libc++abi.a", "libc++.a"}))
        return false;
    std::vector<std::string> stubs;
    switch (target.libc) {
    case Libc::Bionic:
        if (!addPieces({"libunwind.a"}) || !generateAndroidStubs(context.session, target, context.sysroot, stubs, error))
            return false;
        command.arguments.push_back("-Wl,-z,defs");
        for (const std::string &stub : stubs) {
            std::string name = fileNameOf(stub);
            if (name == "libc.so" || name == "libm.so" || name == "libdl.so")
                addFile(stub);
        }
        break;
    case Libc::None:
        break;
    case Libc::Mingw:
        if (!addUnwinder() || !addPieces({"libmingw32.a"}))
            return false;
        break;
    case Libc::Darwin:
        addFile(context.sysroot.libc + "/darwin/libSystem.tbd");
        break;
    case Libc::Musl:
        if (!addUnwinder() || !addPieces({"libc.so"}))
            return false;
        break;
    case Libc::Glibc: {
        if (!addPieces({"libgcc_s.so"}) || !generateGlibcStubs(context.session, target, context.sysroot, context.self, "", stubs, error))
            return false;
        addStubs(stubs);
        std::string nonshared = glibcVariant(target.glibc) + "/libc_nonshared.a";
        if (!addPieces({nonshared.c_str()}))
            return false;
        break;
    }
    case Libc::Freebsd:
    case Libc::Netbsd:
    case Libc::Openbsd:
        if (!addUnwinder() || !generateBsdStubs(context.session, target, context.sysroot, context.self, stubs, error))
            return false;
        addStubs(stubs);
        break;
    }
    if (!addPieces({"libcompiler_rt.a"}))
        return false;
    if (mingw) {
        std::vector<std::string> names(mingwAlwaysLinkedLibraries, mingwAlwaysLinkedLibraries + mingwAlwaysLinkedLibraryCount);
        for (const char *name : {"psapi", "advapi32", "synchronization"}) {
            if (!llvm::is_contained(names, name))
                names.push_back(name);
        }
        std::vector<std::string> paths;
        for (const std::string &name : names) {
            if (!generateMingwImportLibrary(context.session, target, context.sysroot, context.self, "", name, paths, error))
                return false;
        }
        for (const std::string &path : paths)
            addFile(path);
    }
    if (target.libc == Libc::Bionic && !addPieces({"crtend_so.o"}))
        return false;
    if (isBsd(target) && !addPieces({target.libc == Libc::Netbsd ? "crtend.o" : "crtendS.o"}))
        return false;
    if (isBsd(target) && target.libc != Libc::Openbsd && !addPieces({"crtn.o"}))
        return false;
    recipe.commands.push_back(std::move(command));
    return true;
}
