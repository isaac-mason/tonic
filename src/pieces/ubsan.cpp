#include "pieces.h"
#include "pieces/common.h"
#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <fstream>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

bool isUbsanTarget(const Target &target) {
    if (target.os == Os::Macos)
        return true;
    if (target.os == Os::Windows)
        return target.libc == Libc::Mingw;
    if (target.os == Os::Linux)
        return target.libc == Libc::Musl || target.libc == Libc::Glibc;
    return false;
}

bool readSourceList(const std::string &path, std::vector<std::string> &lines, std::string &error) {
    std::ifstream stream(path);
    if (!stream) {
        error = "read source list '" + path + "'";
        return false;
    }
    std::string line;
    while (std::getline(stream, line)) {
        while (!line.empty() && (line.back() == ' ' || line.back() == '\t' || line.back() == '\r'))
            line.pop_back();
        size_t start = 0;
        while (start < line.size() && (line[start] == ' ' || line[start] == '\t'))
            start++;
        if (start < line.size())
            lines.push_back(line.substr(start));
    }
    return true;
}

std::vector<std::string> runtimeFlags(const Target &target) {
    std::vector<std::string> flags = commonFlags(target, true);
    flags.push_back("-ffile-prefix-map=@root@/llvm=llvm-project");
    for (const char *flag : {"-std=c++17", "-fno-rtti", "-fno-exceptions", "-fno-builtin", "-funwind-tables", "-fvisibility=hidden", "-fvisibility-inlines-hidden", "-fno-lto", "-w", "-DNDEBUG", "-DHAVE_RPC_XDR_H=0", "-nostdinc++"})
        flags.push_back(flag);
    if (target.os == Os::Windows)
        flags.push_back("-fms-extensions");
    for (const char *directory : {"@root@/llvm/compiler-rt/lib/", "@root@/llvm/compiler-rt/lib/tsan/rtl", "@root@/llvm/compiler-rt/lib/sanitizer_common", "@root@/llvm/compiler-rt/lib/interception"}) {
        flags.push_back("-I");
        flags.push_back(directory);
    }
    return flags;
}

std::vector<std::string> cxxFlags(const Target &target) {
    std::vector<std::string> flags = commonFlags(target, true);
    flags.push_back("-ffile-prefix-map=@root@/llvm=llvm-project");
    flags.push_back("-O3");
    for (const char *flag : {
             "-D_LIBCPP_ABI_VERSION=1",
             "-D_LIBCPP_ABI_NAMESPACE=__1",
             "-D_LIBCPP_HAS_THREADS=1",
             "-D_LIBCPP_HAS_MONOTONIC_CLOCK",
             "-D_LIBCPP_HAS_TERMINAL",
             "-D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS",
             "-D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS",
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
             "-fvisibility=hidden",
             "-fvisibility-inlines-hidden",
             "-nostdinc++",
             "-std=c++26",
         })
        flags.push_back(flag);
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
    return target.os == Os::Macos ? target.name + ".11.0" : target.name;
}

} // namespace

bool providesUbsan(const PieceRequest &request) {
    return (request.name == "libclang_rt.ubsan_standalone.a" || request.name == "libclang_rt.ubsan_standalone_cxx.a") &&
           isUbsanTarget(request.target);
}

bool buildUbsan(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    bool cxx = request.name == "libclang_rt.ubsan_standalone_cxx.a";
    std::vector<std::string> sources;
    if (cxx) {
        if (!readSourceList(context.sysroot.library + "/pieces/ubsan-cxx-sources.txt", sources, error))
            return false;
    } else {
        for (const char *list : {"sanitizer-common-sources.txt", "sanitizer-coverage-sources.txt", "ubsan-sources.txt", "ubsan-standalone-sources.txt"}) {
            if (!readSourceList(context.sysroot.library + "/pieces/" + list, sources, error))
                return false;
        }
    }

    PieceRecipe recipe;
    recipe.kind = cxx ? "ubsan-cxx" : "ubsan-standalone";
    recipe.target = recipeTarget(target);
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    std::vector<std::string> flags;
    if (cxx) {
        flags = cxxFlags(target);
        flags.push_back("-DHAVE_RPC_XDR_H=0");
        flags.push_back("-funwind-tables");
        flags.push_back("-I");
        flags.push_back("@root@/llvm/compiler-rt/lib/");
        if (target.os == Os::Windows)
            flags.push_back("-fms-extensions");
    } else {
        flags = runtimeFlags(target);
        flags.push_back("-DSANITIZER_SUPPORTS_WEAK_HOOKS=0");
    }

    std::set<std::string> used;
    for (const std::string &name : sources) {
        PieceCompile compile;
        compile.source = "@root@/llvm/compiler-rt/lib/" + name;
        compile.object = pieceObjectName(compile.source, used);
        bool assembly = endsWith(name, ".S");
        for (const std::string &flag : flags) {
            if (!assembly || !startsWith(flag, "-std="))
                compile.flags.push_back(flag);
        }
        recipe.compiles.push_back(std::move(compile));
    }

    PieceArchive archive;
    archive.name = request.name;
    for (const PieceCompile &compile : recipe.compiles)
        archive.objects.push_back(compile.object);
    recipe.archives.push_back(std::move(archive));
    recipe.outputs.push_back(request.name);

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

extern const PieceFamily pieceFamily_ubsan = {
    "ubsan",
    &providesUbsan,
    &buildUbsan,
};
