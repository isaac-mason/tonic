#pragma once

#include "llvm/ADT/StringRef.h"

#include <cstddef>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "cache.h"

struct Target;
struct Sysroot;
struct PieceRecipe;
struct PieceSession;

struct PieceRequest {
    std::string name;
    const Target &target;
    bool pic;
    bool pie;
    bool dynamic;
    bool threadSanitizer = false;
};

struct PieceContext {
    Cache &cache;
    const Sysroot &sysroot;
    const std::string &self;
    int jobs;
    PieceSession &session;
};

struct PieceFamily {
    const char *name;
    bool (*provides)(const PieceRequest &request);
    bool (*build)(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error);
};

struct PieceSession {
    Cache cache;
    bool cacheOpened = false;
    std::string self;
    int jobs = 1;
    bool dryRun = false;
    std::vector<CacheEntry> entries;
    std::vector<std::pair<std::string, std::string>> resolved;
};

extern const PieceFamily *const kPieceFamilies[];
extern const size_t kPieceFamilyCount;
extern const char *const kPieceIdentity;

std::string pieceIdentity();
bool openPieceCache(PieceSession &session, const Sysroot &sysroot, std::string &error);

bool providesPiece(const PieceRequest &request);
bool resolvePiece(PieceSession &session, const Sysroot &sysroot, const PieceRequest &request, std::string &path,
                  std::string &error);
bool buildNamedLibrary(const Target &target, const Sysroot &sysroot, const std::string &self, llvm::StringRef name,
                       std::string &path, std::string &error);
bool addUnwindObjects(const PieceContext &context, const Target &target, PieceRecipe &recipe,
                      std::set<std::string> &used, bool shared, std::string &error);
enum class SharedRuntime { Sanitizer, Cxx, Unwind };
bool addSharedLink(const PieceContext &context, const Target &target, const std::vector<std::string> &flags,
                   const std::vector<std::string> &objects, PieceRecipe &recipe, std::string &error,
                   SharedRuntime runtime = SharedRuntime::Sanitizer);
