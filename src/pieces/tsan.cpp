#include "pieces.h"
#include "pieces/common.h"
#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace {

std::vector<std::string> tsanFlags(const Target &target) {
    std::vector<std::string> flags = commonFlags(target, true);
    flags.push_back("-ffile-prefix-map=@root@/llvm=llvm-project");
    for (const char *flag : {"-std=c++17", "-fno-rtti", "-fno-exceptions", "-fno-builtin", "-funwind-tables",
                             "-fvisibility=hidden", "-fvisibility-inlines-hidden", "-fno-lto", "-w", "-DNDEBUG",
                             "-DHAVE_RPC_XDR_H=0", "-nostdinc++"})
        flags.push_back(flag);
    std::string runtime = "@root@/llvm/compiler-rt/lib";
    for (const char *directory : {"", "tsan/rtl", "sanitizer_common", "interception"}) {
        flags.push_back("-I");
        flags.push_back(directory[0] == '\0' ? runtime : runtime + "/" + directory);
    }
    return flags;
}

} // namespace

bool providesTsan(const PieceRequest &request) {
    const Target &target = request.target;
    if (target.os == Os::Linux && (target.libc == Libc::Musl || target.libc == Libc::Glibc) &&
        (target.arch == Arch::X86_64 || target.arch == Arch::Aarch64) &&
        (request.name == "libclang_rt.tsan.a" || request.name == "libclang_rt.tsan_cxx.a"))
        return true;
    if (target.os == Os::Macos && target.libc == Libc::Darwin &&
        (target.arch == Arch::X86_64 || target.arch == Arch::Aarch64) &&
        request.name == "libclang_rt.tsan_osx_dynamic.dylib")
        return true;
    return false;
}

bool buildTsan(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    const std::string listRoot = context.sysroot.library + "/pieces";
    std::vector<std::string> mainNames;
    for (const char *list : {"sanitizer-common-sources.txt", "sanitizer-coverage-sources.txt",
                             target.os == Os::Macos ? "tsan-darwin-sources.txt" : "tsan-linux-sources.txt",
                             "ubsan-sources.txt"}) {
        if (!readSourceList(listRoot + "/" + list, mainNames, error))
            return false;
    }
    mainNames.push_back(target.arch == Arch::X86_64 ? "tsan/rtl/tsan_rtl_amd64.S" : "tsan/rtl/tsan_rtl_aarch64.S");
    std::vector<std::string> cxxNames;
    if (!readSourceList(listRoot + "/tsan-cxx-sources.txt", cxxNames, error))
        return false;

    std::set<std::string> used;
    std::vector<std::string> mainObjects;
    for (const std::string &name : mainNames)
        mainObjects.push_back(pieceObjectName(name, used));
    std::vector<std::string> cxxObjects;
    for (const std::string &name : cxxNames)
        cxxObjects.push_back(pieceObjectName(name, used));

    bool darwin = target.os == Os::Macos;
    bool wantMain = darwin || request.name == "libclang_rt.tsan.a";
    bool wantCxx = darwin || request.name == "libclang_rt.tsan_cxx.a";

    PieceRecipe recipe;
    recipe.kind = darwin ? "tsan-osx-dynamic" : request.name == "libclang_rt.tsan.a" ? "tsan-tsan" : "tsan-tsan-cxx";
    recipe.target = darwin ? target.name + ".11.0" : target.name;
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    std::vector<std::string> flags = tsanFlags(target);
    addLineTables(flags, target);
    auto addCompiles = [&](const std::vector<std::string> &names, const std::vector<std::string> &objects) {
        for (size_t index = 0; index < names.size(); ++index) {
            PieceCompile compile;
            compile.source = "@root@/llvm/compiler-rt/lib/" + names[index];
            compile.object = objects[index];
            compile.flags = flags;
            if (endsWith(names[index], ".S")) {
                compile.flags.erase(std::remove_if(compile.flags.begin(), compile.flags.end(),
                                                   [](const std::string &flag) { return startsWith(flag, "-std="); }),
                                    compile.flags.end());
            }
            recipe.compiles.push_back(std::move(compile));
        }
    };
    if (wantMain)
        addCompiles(mainNames, mainObjects);
    if (wantCxx)
        addCompiles(cxxNames, cxxObjects);

    if (darwin) {
        std::vector<std::string> objects = mainObjects;
        objects.insert(objects.end(), cxxObjects.begin(), cxxObjects.end());

        std::string output = "libclang_rt.tsan_osx_dynamic.dylib";
        if (!addSharedLink(context, target,
                           {"-o", "@work@/" + output, "-Wl,-install_name,@rpath/" + output, "-Wl,-undefined,dynamic_lookup",
                            "-Wl,-headerpad,32"},
                           objects, SharedRuntime::Sanitizer, recipe, error))
            return false;
        recipe.outputs.push_back(output);
    } else {
        std::string archiveName = request.name;
        PieceArchive archive;
        archive.name = archiveName;
        archive.objects = request.name == "libclang_rt.tsan.a" ? mainObjects : cxxObjects;
        archive.exports = archiveName + ".syms";
        archive.extraExports.push_back("@root@/llvm/compiler-rt/lib/tsan/rtl/tsan.syms.extra");
        recipe.outputs.push_back(archiveName);
        recipe.outputs.push_back(archive.exports);
        recipe.archives.push_back(std::move(archive));
    }

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

extern const PieceFamily pieceFamily_tsan = {
    "tsan",
    &providesTsan,
    &buildTsan,
};
