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
    return isUnwindTarget(request.target) &&
           (request.name == "libunwind.a" ||
            (request.target.libc == Libc::Glibc && request.name == "libgcc_s.so") ||
            (request.target.isWindows && (request.name == "libunwind.dll" || request.name == "libunwind.dll.a")));
}

bool buildUnwind(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    PieceRecipe recipe;
    recipe.kind = "unwind-libunwind";
    recipe.target = target.libc == Libc::Glibc ? target.name + ".2.35" : target.name;
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    if (request.name == "libgcc_s.so") {
        recipe.kind = "unwind-glibc-stub";
        recipe.compiles.push_back({"@root@/pieces/unwind.S", "unwind.o", commonFlags(target, true)});
        recipe.dependencies.push_back({"unwind.map", context.sysroot.library + "/pieces/unwind.map"});
        recipe.commands.push_back({{"ld.lld", "-shared", "-soname", "libgcc_s.so.1", "--version-script", "@unwind.map@",
                                    "-o", "@work@/libgcc_s.so", "@work@/obj/unwind.o"}});
        recipe.outputs.push_back(request.name);
        return runPiece(context.cache, recipe, options, entry, error);
    }

    bool shared = request.name != "libunwind.a";
    std::set<std::string> used;
    std::vector<std::string> names;
    if (!readSourceList(context.sysroot.library + "/pieces/libunwind-sources.txt", names, error))
        return false;

    for (const std::string &name : names) {
        PieceCompile compile;
        compile.source = "@root@/llvm/libunwind/" + name;
        compile.object = pieceObjectName(compile.source, used);
        compile.flags = commonFlags(target, true);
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
        if (!shared)
            compile.flags.push_back("-D_LIBUNWIND_HIDE_SYMBOLS");
        compile.flags.push_back("-Wa,--noexecstack");
        if (!shared) {
            compile.flags.push_back("-fvisibility=hidden");
            compile.flags.push_back("-fvisibility-inlines-hidden");
        }
        if (!shared)
            compile.flags.push_back("-fvisibility-global-new-delete=force-hidden");
        compile.flags.push_back("-D_LIBUNWIND_IS_NATIVE_ONLY");
        compile.flags.push_back("-nostdinc++");
        recipe.compiles.push_back(std::move(compile));
    }
    if (shared) {
        recipe.kind = "unwind-shared";
        std::vector<std::string> objects;
        for (const PieceCompile &compile : recipe.compiles)
            objects.push_back(compile.object);
        if (!addSharedLink(context, target, {"-o", "@work@/libunwind.dll", "-Wl,--out-implib,@work@/libunwind.dll.a"},
                           objects, recipe, error, SharedRuntime::Unwind))
            return false;
        recipe.outputs = {"libunwind.dll", "libunwind.dll.a"};
    } else {
        PieceArchive archive;
        archive.name = "libunwind.a";
        for (const PieceCompile &compile : recipe.compiles)
            archive.objects.push_back(compile.object);
        recipe.archives.push_back(std::move(archive));
        recipe.outputs.push_back("libunwind.a");
    }

    return runPiece(context.cache, recipe, options, entry, error);
}

extern const PieceFamily pieceFamily_unwind = {
    "unwind",
    &providesUnwind,
    &buildUnwind,
};
