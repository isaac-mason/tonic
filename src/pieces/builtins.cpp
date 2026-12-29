#include "llvm/Support/MemoryBuffer.h"

#include "pieces.h"
#include "pieces/common.h"
#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <cstdlib>
#include <string>
#include <vector>

namespace {

bool isBootstrapTarget(const std::string &name) {
    static const char *const targets[] = {
        "x86_64-linux-none",     "aarch64-linux-none",   "x86_64-linux-musl",    "aarch64-linux-musl",
        "x86_64-linux-gnu",      "aarch64-linux-gnu",    "x86_64-macos",         "aarch64-macos",
        "x86_64-windows-gnu",    "aarch64-windows-gnu",  "wasm32-freestanding",  "wasm64-freestanding",
    };
    for (const char *target : targets) {
        if (name == target)
            return true;
    }
    return false;
}

std::string builtinsCompileTarget(const Target &target) {
    if (target.libc == Libc::Bionic)
        return target.clangTriple;
    if (isBsd(target))
        return bsdCompileTarget(target);
    if (endsWith(target.name, "-linux-none"))
        return std::string(archName(target.arch)) + "-linux-musl";
    if (endsWith(target.name, "-macos"))
        return target.name + ".11.0";
    return target.name;
}

bool loadBuiltinsRecipe(const PieceContext &context, const Target &target, PieceRecipe &recipe, std::string &error) {
    std::string listPath = context.sysroot.library + "/pieces/builtins-" + target.name + ".txt";
    auto buffer = llvm::MemoryBuffer::getFile(listPath);
    if (!buffer) {
        error = "read '" + listPath + "': " + buffer.getError().message();
        return false;
    }
    llvm::StringRef text = (*buffer)->getBuffer();
    PieceArchive archive;
    archive.name = "libcompiler_rt.a";
    std::string content = text.str();
    size_t start = 0;
    while (start < content.size()) {
        size_t end = content.find('\n', start);
        if (end == std::string::npos)
            end = content.size();
        std::vector<std::string> tokens;
        size_t index = start;
        while (index < end) {
            while (index < end && (content[index] == ' ' || content[index] == '\t' || content[index] == '\r'))
                ++index;
            size_t tokenStart = index;
            while (index < end && content[index] != ' ' && content[index] != '\t' && content[index] != '\r')
                ++index;
            if (index > tokenStart)
                tokens.push_back(content.substr(tokenStart, index - tokenStart));
        }
        start = end + 1;
        if (tokens.empty())
            continue;
        if (tokens.size() < 3) {
            error = "malformed line in '" + listPath + "'";
            return false;
        }
        PieceCompile compile;
        compile.source = (tokens[1].rfind("pieces/", 0) == 0 ? "@root@/" : "@root@/llvm/compiler-rt/lib/builtins/") + tokens[1];
        compile.object = tokens[0];
        compile.flags.assign(tokens.begin() + 2, tokens.end());
        compile.flags.push_back("-ffile-prefix-map=@root@/llvm=llvm-project");
        compile.flags.push_back("-w");
        archive.objects.push_back(compile.object);
        recipe.compiles.push_back(std::move(compile));
    }
    if (recipe.compiles.empty()) {
        error = "no sources in '" + listPath + "'";
        return false;
    }
    recipe.archives.push_back(std::move(archive));
    recipe.outputs.push_back("libcompiler_rt.a");
    return true;
}

} // namespace

bool providesBuiltins(const PieceRequest &request) {
    return request.name == "libcompiler_rt.a" &&
           (request.target.libc != Libc::None || isBootstrapTarget(request.target.name));
}

bool buildBuiltins(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    PieceRecipe recipe;
    recipe.kind = "builtins-libcompiler_rt";
    recipe.target = builtinsCompileTarget(target);
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();
    if (!loadBuiltinsRecipe(context, target, recipe, error))
        return false;

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    if (const char *jobs = std::getenv("TONIC_JOBS"); target.libc == Libc::Bionic && jobs) {
        int limit;
        if (!llvm::StringRef(jobs).getAsInteger(10, limit) && limit > 0 && limit < options.jobs)
            options.jobs = limit;
    }
    return runPiece(context.cache, recipe, options, entry, error);
}

extern const PieceFamily pieceFamily_builtins = {
    "builtins",
    &providesBuiltins,
    &buildBuiltins,
};
