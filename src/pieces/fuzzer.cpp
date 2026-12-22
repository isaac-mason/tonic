#include "pieces.h"
#include "pieces/common.h"
#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <algorithm>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

bool providesFuzzer(const PieceRequest &request) {
    const Target &target = request.target;
    return target.os == Os::Macos && target.libc == Libc::Darwin && request.name == "libclang_rt.fuzzer.a";
}

std::vector<std::string> fuzzerFlags(const Target &target) {
    std::vector<std::string> flags = commonFlags(target, true);
    for (const char *flag : {"-ffile-prefix-map=@root@/llvm=llvm-project", "-std=c++17", "-fno-exceptions", "-fno-builtin",
                             "-funwind-tables", "-fno-omit-frame-pointer", "-fno-lto", "-w", "-DNDEBUG", "-nostdinc++"})
        flags.push_back(flag);
    std::vector<std::string> defines = cxxDefines(target);
    flags.insert(flags.end(), defines.begin(), defines.end());
    for (const char *directory : {"@root@/libcxx/include", "@root@/llvm/libcxxabi/include", "@root@/llvm/compiler-rt/include"}) {
        flags.push_back("-I");
        flags.push_back(directory);
    }
    return flags;
}

bool buildFuzzer(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const std::string &root = context.sysroot.library;
    PieceRecipe recipe;
    recipe.kind = "fuzzer";
    recipe.target = request.target.name + ".11.0";
    recipe.sourceRoot = root;
    recipe.identity = pieceIdentity();

    std::vector<std::string> paths;
    if (!readDirectory(root + "/llvm/compiler-rt/lib/fuzzer", paths, error))
        return false;
    std::sort(paths.begin(), paths.end());
    std::set<std::string> used;
    PieceArchive archive;
    archive.name = request.name;
    for (const std::string &path : paths) {
        std::string name = fileNameOf(path);
        if (!endsWith(name, ".cpp") || name == "FuzzerInterceptors.cpp")
            continue;
        PieceCompile compile;
        compile.source = "@root@/llvm/compiler-rt/lib/fuzzer/" + name;
        compile.object = pieceObjectName(compile.source, used);
        compile.flags = fuzzerFlags(request.target);
        archive.objects.push_back(compile.object);
        recipe.compiles.push_back(std::move(compile));
    }
    recipe.archives.push_back(std::move(archive));
    recipe.outputs.push_back(request.name);

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

} // namespace

extern const PieceFamily pieceFamily_fuzzer = {
    "fuzzer",
    &providesFuzzer,
    &buildFuzzer,
};
