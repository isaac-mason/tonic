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

enum Supports : unsigned {
    LINUX = 1,
    MACOS = 2,
    MINGW = 4,
};

struct Runtime {
    const char *name;
    unsigned supports;
    const char *directory;
    std::vector<const char *> lists;
    std::vector<const char *> flags;
};

const char *const kDynamicSuffix = "_osx_dynamic.dylib";

const std::vector<Runtime> &runtimes() {
    static const std::vector<Runtime> table = {
        {"lsan", LINUX | MACOS, "lsan/", {"lsan-standalone", "lsan", "sanitizer-common", "sanitizer-coverage"}, {}},
        {"rtsan", MACOS, "rtsan/", {"rtsan", "sanitizer-common", "sanitizer-coverage"}, {"-DSANITIZER_COMMON_NO_REDEFINE_BUILTINS"}},
        {"tysan", MACOS, "tysan/", {"tysan", "sanitizer-common", "sanitizer-coverage", "ubsan"}, {"-ffreestanding", "-DTYSAN_DYNAMIC=1"}},
        {"ubsan_minimal", MACOS, "ubsan_minimal/", {"ubsan-minimal"}, {"-DSANITIZER_COMMON_NO_REDEFINE_BUILTINS"}},
        {"profile", LINUX | MACOS | MINGW, "profile/", {"profile"}, {}},
    };
    return table;
}

unsigned supportBit(const Target &target) {
    if (target.arch != Arch::X86_64 && target.arch != Arch::Aarch64)
        return 0;
    if (target.os == Os::Linux && (target.libc == Libc::Musl || target.libc == Libc::Glibc))
        return LINUX;
    if (target.os == Os::Macos && target.libc == Libc::Darwin)
        return MACOS;
    if (target.os == Os::Windows && target.libc == Libc::Mingw)
        return MINGW;
    return 0;
}

bool isDynamic(const Runtime &runtime, const Target &target) {
    if (target.os != Os::Macos)
        return false;
    llvm::StringRef name = runtime.name;
    return name == "lsan" || name == "rtsan" || name == "tysan";
}

std::string pieceName(const Runtime &runtime, const Target &target) {
    return std::string("libclang_rt.") + runtime.name + (isDynamic(runtime, target) ? kDynamicSuffix : ".a");
}

const Runtime *findRuntime(const PieceRequest &request) {
    unsigned bit = supportBit(request.target);
    for (const Runtime &runtime : runtimes()) {
        if ((runtime.supports & bit) && request.name == pieceName(runtime, request.target))
            return &runtime;
    }
    return nullptr;
}

std::vector<std::string> compileFlags(const Runtime &runtime, const std::string &source, const Target &target) {
    bool c = endsWith(source, ".c");
    bool assembly = endsWith(source, ".S");
    std::vector<std::string> flags = commonFlags(target, true);
    flags.push_back("-ffile-prefix-map=@root@/llvm=llvm-project");
    if (!c && !assembly) {
        flags.push_back("-std=c++17");
        flags.push_back("-fno-rtti");
        flags.push_back("-nostdinc++");
    }
    for (const char *flag : {"-fno-exceptions", "-fno-builtin", "-funwind-tables", "-fvisibility=hidden",
                             "-fvisibility-inlines-hidden", "-fno-lto", "-w", "-DNDEBUG", "-DHAVE_RPC_XDR_H=0"})
        flags.push_back(flag);
    if (startsWith(source, "profile/")) {
        flags.push_back("-DCOMPILER_RT_HAS_ATOMICS=1");
        if (target.os != Os::Windows) {
            for (const char *flag : {"-DCOMPILER_RT_HAS_FCNTL_LCK=1", "-DCOMPILER_RT_HAS_FLOCK=1", "-DCOMPILER_RT_HAS_UNAME=1"})
                flags.push_back(flag);
        }
    }
    if (startsWith(source, runtime.directory))
        flags.insert(flags.end(), runtime.flags.begin(), runtime.flags.end());
    for (const char *directory : {"@root@/llvm/compiler-rt/lib", "@root@/llvm/compiler-rt/include"}) {
        flags.push_back("-I");
        flags.push_back(directory);
    }
    return flags;
}

bool providesRuntime(const PieceRequest &request) {
    return findRuntime(request) != nullptr;
}

bool buildRuntime(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Runtime &runtime = *findRuntime(request);
    const Target &target = request.target;
    std::vector<std::string> names;
    for (const char *list : runtime.lists) {
        if (!readSourceList(context.sysroot.library + "/pieces/" + list + "-sources.txt", names, error))
            return false;
    }

    PieceRecipe recipe;
    recipe.kind = std::string("runtime-") + runtime.name;
    recipe.target = target.os == Os::Macos ? target.name + ".11.0" : target.name;
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    std::set<std::string> used;
    std::vector<std::string> objects;
    for (const std::string &name : names) {
        PieceCompile compile;
        compile.source = "@root@/llvm/compiler-rt/lib/" + name;
        compile.object = pieceObjectName(compile.source, used);
        compile.flags = compileFlags(runtime, name, target);
        if (!startsWith(runtime.directory, "profile/"))
            addLineTables(compile.flags, target);
        if (isDynamic(runtime, target))
            compile.flags.push_back("-ftls-model=initial-exec");
        objects.push_back(compile.object);
        recipe.compiles.push_back(std::move(compile));
    }

    if (isDynamic(runtime, target)) {
        if (!addSharedLink(context, target,
                           {"-o", "@work@/" + request.name, "-Wl,-install_name,@rpath/" + request.name,
                            "-Wl,-undefined,dynamic_lookup", "-Wl,-headerpad,32"},
                           objects, SharedRuntime::Sanitizer, recipe, error))
            return false;
    } else {
        PieceArchive archive;
        archive.name = request.name;
        archive.objects = std::move(objects);
        recipe.archives.push_back(std::move(archive));
    }
    recipe.outputs.push_back(request.name);

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

} // namespace

extern const PieceFamily pieceFamily_runtimes = {
    "runtimes",
    &providesRuntime,
    &buildRuntime,
};
