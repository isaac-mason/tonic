#include "pieces.h"
#include "pieces/common.h"
#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <fstream>
#include <set>
#include <string>
#include <vector>

namespace {

bool readSourceList(const std::string &path, std::vector<std::string> &sources, std::string &error) {
    std::ifstream stream(path);
    if (!stream) {
        error = "read '" + path + "'";
        return false;
    }
    std::string line;
    while (std::getline(stream, line)) {
        size_t start = line.find_first_not_of(" \t\r\n");
        if (start == std::string::npos)
            continue;
        size_t end = line.find_last_not_of(" \t\r\n");
        sources.push_back(line.substr(start, end - start + 1));
    }
    return true;
}

std::vector<std::string> mingwFlags(const Target &target, bool runtime) {
    std::vector<std::string> flags = commonFlags(target, false, !runtime);
    flags.insert(flags.end(), {"-w", "-std=gnu11", "-D__USE_MINGW_ANSI_STDIO=0", "-isystem",
                               "@root@/libc/include/any-windows-any"});
    if (runtime) {
        flags.insert(flags.end(), {"-D__MSVCRT_VERSION__=0x700", "-D_CRTBLD", "-D_SYSCRT=1",
                                   "-D_WIN32_WINNT=0x0f00", "-DCRTDLL=1", "-DHAVE_CONFIG_H", "-I",
                                   "@root@/libc/mingw/include"});
    }
    return flags;
}

} // namespace

bool providesMingw(const PieceRequest &request) {
    if (request.name != "crt2.o" && request.name != "dllcrt2.o" && request.name != "libmingw32.a")
        return false;
    return request.target.name == "x86_64-windows-gnu" || request.target.name == "aarch64-windows-gnu";
}

bool buildMingw(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    PieceRecipe recipe;
    recipe.target = target.name;
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();
    std::set<std::string> used;

    if (request.name == "crt2.o" || request.name == "dllcrt2.o") {
        bool executable = request.name == "crt2.o";
        recipe.kind = executable ? "mingw-crt2" : "mingw-dllcrt2";
        PieceCompile compile;
        compile.source = executable ? "@root@/libc/mingw/crt/crtexe.c" : "@root@/libc/mingw/crt/crtdll.c";
        compile.object = executable ? "@work@/crt2.o" : "@work@/dllcrt2.o";
        compile.flags = mingwFlags(target, true);
        recipe.compiles.push_back(std::move(compile));
        recipe.outputs.push_back(request.name);
    } else {
        recipe.kind = "mingw-mingw32";
        std::vector<std::string> sources;
        if (!readSourceList(context.sysroot.library + "/pieces/mingw-generic-sources.txt", sources, error))
            return false;
        std::string archList = target.arch == Arch::X86_64 ? "mingw-x86-sources.txt" : "mingw-arm-sources.txt";
        if (!readSourceList(context.sysroot.library + "/pieces/" + archList, sources, error))
            return false;
        for (const std::string &source : sources) {
            PieceCompile compile;
            compile.source = "@root@/libc/mingw/" + source;
            compile.object = pieceObjectName(source, used);
            compile.flags = mingwFlags(target, true);
            recipe.compiles.push_back(std::move(compile));
        }
        sources.clear();
        if (!readSourceList(context.sysroot.library + "/pieces/mingw-winpthreads-sources.txt", sources, error))
            return false;
        for (const std::string &source : sources) {
            PieceCompile compile;
            compile.source = "@root@/libc/mingw/" + source;
            compile.object = pieceObjectName(source, used);
            compile.flags = mingwFlags(target, false);
            compile.flags.push_back("-DIN_WINPTHREAD");
            recipe.compiles.push_back(std::move(compile));
        }
        PieceArchive archive;
        archive.name = "libmingw32.a";
        for (const PieceCompile &compile : recipe.compiles)
            archive.objects.push_back(compile.object);
        recipe.archives.push_back(std::move(archive));
        recipe.outputs.push_back("libmingw32.a");
    }

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

extern const PieceFamily pieceFamily_mingw = {
    "mingw",
    &providesMingw,
    &buildMingw,
};
