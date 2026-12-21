#include "pieces/registry.h"

#include "clang/Basic/Version.h"
#include "llvm/Support/FileSystem.h"

#include "sysroot.h"
#include "target.h"

std::string pieceIdentity() {
    return "tonic " + clang::getClangFullVersion() + " " + kPieceIdentity;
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
    std::string key = request.name + '\0' + request.target.name + (request.pic ? "P" : "-") + (request.pie ? "E" : "-") +
                      (request.dynamic ? "D" : "-");
    for (const auto &known : session.resolved) {
        if (known.first == key) {
            path = known.second;
            return true;
        }
    }
    if (!session.cacheOpened) {
        if (!session.cache.open("", error)) {
            error = "tonic: " + request.target.name + ": failed to build " + request.name + ": " + error;
            return false;
        }
        session.cacheOpened = true;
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
