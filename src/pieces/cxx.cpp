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

bool isCxxTarget(const Target &target) {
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

std::vector<std::string> cxxFlags(const Target &target) {
    std::vector<std::string> flags = commonFlags(target, true);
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

bool buildLibrary(const PieceContext &context, const PieceRequest &request, CacheEntry &entry,
                  std::vector<std::string> sources, bool abi, std::string &error) {
    const Target &target = request.target;
    PieceRecipe recipe;
    recipe.kind = abi ? "cxx-libcxxabi" : "cxx-libcxx";
    recipe.target = recipeTarget(target);
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    std::set<std::string> used;
    for (const std::string &name : sources) {
        PieceCompile compile;
        compile.source = std::string("@root@/llvm/") + (abi ? "libcxxabi/" : "libcxx/") + name;
        compile.object = pieceObjectName(compile.source, used);
        compile.flags = cxxFlags(target);
        if (abi) {
            for (const char *flag : {"-D_LIBCXXABI_BUILDING_LIBRARY", "-fstrict-aliasing", "-funwind-tables", "-D_LIBCXXABI_ASSERT(expr,msg)=((void)0)"})
                compile.flags.push_back(flag);
            if (target.libc == Libc::Glibc)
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

    PieceArchive archive;
    archive.name = abi ? "libc++abi.a" : "libc++.a";
    for (const PieceCompile &compile : recipe.compiles)
        archive.objects.push_back(compile.object);
    recipe.outputs.push_back(abi ? "libc++abi.a" : "libc++.a");
    recipe.archives.push_back(std::move(archive));

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

} // namespace

bool providesCxx(const PieceRequest &request) {
    return (request.name == "libc++.a" || request.name == "libc++abi.a") && isCxxTarget(request.target);
}

bool buildCxx(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    bool abi = request.name == "libc++abi.a";
    std::vector<std::string> sources;
    if (!readSourceList(context.sysroot.library + (abi ? "/pieces/libcxxabi-sources.txt" : "/pieces/libcxx-sources.txt"),
                        sources, error))
        return false;
    std::vector<std::string> selected;
    for (const std::string &name : sources) {
        if (!abi && startsWith(name, "src/support/win32/") && request.target.os != Os::Windows)
            continue;
        if (abi && name == "src/cxa_noexception.cpp")
            continue;
        selected.push_back(name);
    }
    return buildLibrary(context, request, entry, std::move(selected), abi, error);
}

extern const PieceFamily pieceFamily_cxx = {
    "cxx",
    &providesCxx,
    &buildCxx,
};
