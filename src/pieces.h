#pragma once

#include <cstddef>
#include <set>
#include <string>
#include <vector>

#include "cache.h"

// A piece recipe runs only from inside Cache::getOrBuild's builder. The
// processes it starts are compiler and archiver children, never a program that
// opens any cache, so a piece build cannot re-enter or deadlock the cache.

struct PieceCompile {
    std::string source;
    std::string object; // a bare file name
    std::vector<std::string> flags;
};

struct PieceArchive {
    std::string name;
    std::vector<std::string> objects; // members in order
    std::string exports; // when set, the file that lists what a program must export for this runtime
    std::vector<std::string> extraExports; // files of further names for that list
};

struct PieceCommand {
    std::vector<std::string> arguments; // run as <tonic> <arguments...>
};

struct PieceDependency {
    std::string name; // command arguments refer to it as @name@
    std::string path;
};

struct PieceRecipe {
    std::string kind; // mixed into the key
    std::string target; // the exact string given to -target
    std::string identity; // the caller's compiler and recipe identity, mixed into the key as is
    std::string sourceRoot; // registered as cache prefix 1
    std::vector<PieceDependency> dependencies; // resolved before the key is computed
    std::vector<PieceCompile> compiles; // run first, in parallel
    std::string strongSymbols; // when set, the file that lists which names the objects must not define as weak
    std::vector<PieceArchive> archives; // then in order
    std::vector<PieceCommand> commands; // then in order
    std::vector<std::string> outputs; // files in the work directory to publish, by name
};

struct PieceRunnerOptions {
    std::string tonic;
    int jobs = 1;
    size_t commandLimit = 0; // 0: the system limit
};

bool runPiece(Cache &cache, const PieceRecipe &recipe, const PieceRunnerOptions &options, CacheEntry &entry,
              std::string &error);
bool runPieceTool(const std::string &tonic, const std::vector<std::string> &arguments, const std::string &output,
                  std::string &error);
std::string pieceObjectName(const std::string &source, std::set<std::string> &used);
