#include "glibc_symbols.h"
#include "libraries.h"
#include "pieces.h"
#include "pieces/common.h"
#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

bool isCxxTarget(const Target &target) {
    if (target.isDarwin)
        return true;
    if (target.os == Os::Windows)
        return target.libc == Libc::Mingw;
    if (target.os == Os::Linux)
        return target.libc == Libc::Musl || target.libc == Libc::Glibc || target.libc == Libc::Bionic;
    return isBsd(target);
}

std::vector<std::string> cxxFlags(const Target &target, bool shared) {
    std::vector<std::string> flags = commonFlags(target, true);
    flags.push_back("-O3");
    for (const char *flag : {
             "-D_LIBCPP_ABI_VERSION=1",
             "-D_LIBCPP_ABI_NAMESPACE=__1",
             "-D_LIBCPP_HAS_THREADS=1",
             "-D_LIBCPP_HAS_MONOTONIC_CLOCK",
             "-D_LIBCPP_HAS_TERMINAL",
             "-D_LIBCPP_HAS_VENDOR_AVAILABILITY_ANNOTATIONS=0",
             "-D_LIBCPP_HAS_FILESYSTEM",
             "-D_LIBCPP_HAS_RANDOM_DEVICE",
             "-D_LIBCPP_HAS_LOCALIZATION",
             "-D_LIBCPP_HAS_UNICODE",
             "-D_LIBCPP_HAS_WIDE_CHARACTERS",
             "-D_LIBCPP_HAS_NO_STD_MODULES",
             "-D_LIBCPP_PSTL_BACKEND_SERIAL",
             "-D_LIBCPP_HARDENING_MODE_DEFAULT=_LIBCPP_HARDENING_MODE_NONE",
             "-D_LIBCPP_ASSERTION_SEMANTIC_DEFAULT=_LIBCPP_ASSERTION_SEMANTIC_HARDENING_DEPENDENT",
             "-w",
             "-DNDEBUG",
             "-D_LIBCPP_BUILDING_LIBRARY",
             "-fvisibility-inlines-hidden",
             "-nostdinc++",
             "-std=c++26",
         })
        flags.push_back(flag);
    if (!shared) {
        flags.push_back("-D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS");
        flags.push_back("-D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS");
        // Clang otherwise makes these weak definitions public even under -fvisibility=hidden.
        if (isIos(target))
            flags.push_back("-fvisibility-global-new-delete=force-hidden");
    }
    if (!shared || target.os != Os::Windows)
        flags.push_back("-fvisibility=hidden");
    flags.push_back(target.libc == Libc::Musl ? "-D_LIBCPP_HAS_MUSL_LIBC=1" : "-D_LIBCPP_HAS_MUSL_LIBC=0");
    if (target.os == Os::Linux)
        flags.push_back("-D_LIBCPP_HAS_TIME_ZONE_DATABASE");
    for (const char *directory : {"@root@/libcxx/include", "@root@/llvm/libcxxabi/include", "@root@/llvm/libcxx/src"}) {
        flags.push_back("-I");
        flags.push_back(directory);
    }
    return flags;
}

std::string recipeTarget(const Target &target) {
    if (target.isDarwin)
        return darwinCompileTarget(target);
    if (isBsd(target))
        return bsdCompileTarget(target);
    if (target.libc == Libc::Glibc)
        return target.name + "." + versionText(target.glibc, '.');
    return target.name;
}

bool addCompiles(const PieceContext &context, const PieceRequest &request, PieceRecipe &recipe,
                 std::set<std::string> &used, bool abi, bool shared, std::string &error) {
    const Target &target = request.target;
    std::vector<std::string> sources;
    if (!readSourceList(context.sysroot.library + (abi ? "/pieces/libcxxabi-sources.txt" : "/pieces/libcxx-sources.txt"),
                        sources, error))
        return false;
    for (const std::string &name : sources) {
        if (!abi && startsWith(name, "src/support/win32/") && target.os != Os::Windows)
            continue;
        if (abi && name == "src/cxa_noexception.cpp")
            continue;
        // libc++ defines operator new and delete too, and one library cannot hold both.
        if (abi && shared && name == "src/stdlib_new_delete.cpp")
            continue;
        PieceCompile compile;
        compile.source = std::string("@root@/llvm/") + (abi ? "libcxxabi/" : "libcxx/") + name;
        compile.object = pieceObjectName(compile.source, used);
        compile.flags = cxxFlags(target, shared);
        if (request.threadSanitizer)
            compile.flags.push_back("-fsanitize=thread");
        if (abi) {
            for (const char *flag : {"-D_LIBCXXABI_BUILDING_LIBRARY", "-fstrict-aliasing", "-funwind-tables", "-D_LIBCXXABI_ASSERT(expr,msg)=((void)0)"})
                compile.flags.push_back(flag);
            // LLD calls __tls_get_addr through a PLT that nothing fills in a static Hexagon program.
            if (target.arch == Arch::Hexagon && !shared)
                compile.flags.push_back("-ftls-model=initial-exec");
            if (target.libc == Libc::Bionic || (target.libc == Libc::Glibc && compareVersions(target.glibc, {2, 18, 0}) >= 0))
                compile.flags.push_back("-DHAVE___CXA_THREAD_ATEXIT_IMPL");
        } else {
            for (const char *flag : {"-DLIBC_NAMESPACE=__llvm_libc_common_utils", "-DLIBCXX_BUILDING_LIBCXXABI", "-D_LIBCPP_HAS_NO_PRAGMA_SYSTEM_HEADER", "-faligned-allocation", "-I"}) {
                if (std::string(flag) == "-I") {
                    compile.flags.push_back("-I");
                    compile.flags.push_back("@root@/llvm/libc");
                } else {
                    compile.flags.push_back(flag);
                }
            }
        }
        recipe.compiles.push_back(std::move(compile));
    }
    return true;
}

} // namespace

bool providesCxx(const PieceRequest &request) {
    return isCxxTarget(request.target) &&
           (request.name == "libc++.a" || request.name == "libc++abi.a" ||
            (!request.threadSanitizer && (request.name == sharedCxxFile(request.target) || request.name == sharedCxxLinkFile(request.target))));
}

bool buildCxx(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    bool abi = request.name == "libc++abi.a";
    bool shared = !abi && request.name != "libc++.a";
    PieceRecipe recipe;
    recipe.kind = shared ? "cxx-shared" : abi ? "cxx-libcxxabi" : "cxx-libcxx";
    recipe.target = recipeTarget(target);
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    std::set<std::string> used;
    if (!addCompiles(context, request, recipe, used, abi, shared, error))
        return false;
    if (shared && !addCompiles(context, request, recipe, used, true, true, error))
        return false;
    // Libraries that the NDK built for Android before 10 take emulated thread-locals from the shared runtime.
    if (shared && target.libc == Libc::Bionic) {
        PieceCompile compile;
        compile.source = "@root@/llvm/compiler-rt/lib/builtins/emutls.c";
        compile.object = pieceObjectName(compile.source, used);
        compile.flags = commonFlags(target, false);
        for (const char *flag : {"-O3", "-std=gnu11", "-fPIC", "-fno-builtin", "-w", "-DNDEBUG"})
            compile.flags.push_back(flag);
        recipe.compiles.push_back(std::move(compile));
    }
    std::vector<std::string> objects;
    for (const PieceCompile &compile : recipe.compiles)
        objects.push_back(compile.object);

    if (shared) {
        std::string file = sharedCxxFile(target);
        recipe.outputs.push_back(file);
        std::vector<std::string> flags = {"-o", "@work@/" + file};
        if (target.os == Os::Windows) {
            std::string importLibrary = sharedCxxLinkFile(target);
            flags.push_back("-Wl,--out-implib,@work@/" + importLibrary);
            recipe.outputs.push_back(importLibrary);
        } else if (target.isDarwin) {
            flags.push_back("-Wl,-install_name,@rpath/" + file);
            recipe.strongSymbols = "@root@/llvm/libcxx/lib/notweak.exp";
        } else {
            flags.push_back("-Wl,-soname," + file);
            if (!sharedUnwinderFile(target).empty())
                flags.push_back("-Wl,-rpath,$ORIGIN");
            if (isBsd(target))
                flags.push_back("-Wl,-z,origin");
        }
        // The runtime's start files, builtins and stubs must use the same minimum API as its objects.
        Target linkTarget = target;
        if (target.libc == Libc::Bionic && !parseTarget(recipe.target, linkTarget, error))
            return false;
        if (!addSharedLink(context, linkTarget, flags, objects, SharedRuntime::Cxx, recipe, error))
            return false;
    } else {
        PieceArchive archive;
        archive.name = request.name;
        archive.objects = std::move(objects);
        recipe.outputs.push_back(request.name);
        recipe.archives.push_back(std::move(archive));
    }

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

extern const PieceFamily pieceFamily_cxx = {
    "cxx",
    &providesCxx,
    &buildCxx,
};
