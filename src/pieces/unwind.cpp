#include "pieces.h"
#include "pieces/common.h"
#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <set>
#include <string>
#include <vector>

namespace {

bool isUnwindTarget(const Target &target) {
    return (target.os == Os::Linux && (target.libc == Libc::Musl || target.libc == Libc::Glibc)) ||
           (target.os == Os::Windows && target.libc == Libc::Mingw);
}

}

bool providesUnwind(const PieceRequest &request) {
    return request.name == "libunwind.a" && isUnwindTarget(request.target);
}

bool buildUnwind(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    PieceRecipe recipe;
    recipe.kind = "unwind-libunwind";
    recipe.target = target.name;
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    std::set<std::string> used;
    for (const char *name : {"libunwind.cpp", "Unwind-EHABI.cpp", "Unwind-seh.cpp", "UnwindLevel1.c", "UnwindLevel1-gcc-ext.c", "Unwind-sjlj.c", "Unwind-wasm.c", "UnwindRegistersRestore.S", "UnwindRegistersSave.S"}) {
        PieceCompile compile;
        compile.source = std::string("@root@/llvm/libunwind/src/") + name;
        compile.object = pieceObjectName(compile.source, used);
        compile.flags = commonFlags(target, false);
        if (endsWith(compile.source, ".c")) {
            compile.flags.push_back("-std=c99");
            compile.flags.push_back("-fexceptions");
        } else if (endsWith(compile.source, ".cpp")) {
            compile.flags.push_back("-fno-exceptions");
            compile.flags.push_back("-fno-rtti");
        }
        compile.flags.push_back("-w");
        compile.flags.push_back("-I");
        compile.flags.push_back("@root@/llvm/libunwind/include");
        for (const char *flag : {"-D_LIBUNWIND_HIDE_SYMBOLS", "-Wa,--noexecstack", "-fvisibility=hidden", "-fvisibility-inlines-hidden", "-fvisibility-global-new-delete=force-hidden", "-D_LIBUNWIND_IS_NATIVE_ONLY", "-nostdinc++"})
            compile.flags.push_back(flag);
        recipe.compiles.push_back(std::move(compile));
    }

    PieceArchive archive;
    archive.name = "libunwind.a";
    for (const PieceCompile &compile : recipe.compiles)
        archive.objects.push_back(compile.object);
    recipe.archives.push_back(std::move(archive));
    recipe.outputs.push_back("libunwind.a");

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

extern const PieceFamily pieceFamily_unwind = {
    "unwind",
    &providesUnwind,
    &buildUnwind,
};
