#include "pieces/registry.h"

#include "clang/Basic/Version.h"
#include "llvm/Support/FileSystem.h"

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
