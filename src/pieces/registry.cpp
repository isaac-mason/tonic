#include "pieces/registry.h"

#include "clang/Basic/Version.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/FileSystem.h"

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
        path = sysroot.pieces + "/" + request.name;
        if (!llvm::sys::fs::exists(path)) {
            error = "tonic: missing " + path;
            return false;
        }
        return true;
    }
    if (session.dryRun) {
        path = request.name;
        return true;
    }
    std::string key = request.name + '\0' + request.target.name + (request.pic ? "P" : "-") + (request.pie ? "E" : "-") +
                      (request.dynamic ? "D" : "-");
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

bool addSharedLink(const PieceContext &context, const Target &target, const std::vector<std::string> &flags,
                   const std::vector<std::string> &objects, PieceRecipe &recipe, std::string &error) {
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

    bool mingw = target.libc == Libc::Mingw;
    if (mingw && !addPieces({"dllcrt2.o"}))
        return false;
    for (const std::string &object : objects)
        command.arguments.push_back("@work@/obj/" + object);
    if (!addPieces({"libc++abi.a", "libc++.a"}))
        return false;
    if (mingw) {
        if (!addPieces({"libunwind.a", "libmingw32.a"}))
            return false;
    } else {
        addFile(context.sysroot.libc + "/darwin/libSystem.tbd");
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
    recipe.commands.push_back(std::move(command));
    return true;
}
