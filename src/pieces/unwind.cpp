#include "libraries.h"
#include "pieces.h"
#include "pieces/common.h"
#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"
#include "target_names.h"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace {

bool isUnwindTarget(const Target &target) {
    return (target.os == Os::Linux && (target.libc == Libc::Musl || target.libc == Libc::Glibc || target.libc == Libc::Bionic)) ||
           (target.os == Os::Windows && target.libc == Libc::Mingw) || isBsd(target);
}

std::string unwindTarget(const Target &target) {
    if (isBsd(target))
        return bsdCompileTarget(target);
    if (target.libc != Libc::Glibc)
        return target.name;
    unsigned minor = 35;
    if (const LibcTarget *row = findLibcTarget(target.arch, Os::Linux, target.abi))
        minor = std::max(minor, row->oldestGlibc.minor);
    return target.name + ".2." + std::to_string(minor);
}

}

bool providesUnwind(const PieceRequest &request) {
    return (request.name == "libunwind.a" && isUnwindTarget(request.target)) ||
           (request.name == "libgcc_s.so" && request.target.libc == Libc::Glibc) ||
           (!sharedUnwinderFile(request.target).empty() &&
            (request.name == sharedUnwinderFile(request.target) || request.name == sharedUnwinderLinkFile(request.target)));
}

bool buildUnwind(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    PieceRecipe recipe;
    recipe.kind = "unwind-libunwind";
    recipe.target = unwindTarget(target);
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    if (request.name == "libgcc_s.so") {
        recipe.kind = "unwind-glibc-stub";
        recipe.compiles.push_back({"@root@/pieces/unwind.S", "unwind.o", commonFlags(target, true)});
        std::string map = archFamily(target.arch) == ArchFamily::Arm ? "unwind-arm.map" : "unwind.map";
        recipe.dependencies.push_back({"unwind.map", context.sysroot.library + "/pieces/" + map});
        PieceCommand command;
        command.arguments = {"ld.lld", "-shared", "-soname", "libgcc_s.so.1", "--version-script", "@unwind.map@"};
        if (target.arch == Arch::S390x || target.arch == Arch::Sparc64) {
            recipe.dependencies.push_back({"unwind-glibc-2.2.map", context.sysroot.library + "/pieces/unwind-glibc-2.2.map"});
            command.arguments.insert(command.arguments.end(), {"--version-script", "@unwind-glibc-2.2.map@"});
        }
        command.arguments.insert(command.arguments.end(), {"-o", "@work@/libgcc_s.so", "@work@/obj/unwind.o"});
        recipe.commands.push_back(std::move(command));
        recipe.outputs.push_back(request.name);
        return runPiece(context.cache, recipe, options, entry, error);
    }

    bool shared = request.name != "libunwind.a";
    std::vector<std::string> names;
    if (!readSourceList(context.sysroot.library + "/pieces/libunwind-sources.txt", names, error))
        return false;

    std::set<std::string> used;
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
        if (archFamily(target.arch) == ArchFamily::Arm && floatAbi(target.abi) != FloatAbi::Soft)
            compile.flags.push_back("-DCOMPILER_RT_ARMHF_TARGET");
        compile.flags.push_back("-I");
        compile.flags.push_back("@root@/llvm/libunwind/include");
        for (const char *flag : {"-Wa,--noexecstack", "-D_LIBUNWIND_IS_NATIVE_ONLY", "-nostdinc++"})
            compile.flags.push_back(flag);
        if (!shared) {
            for (const char *flag : {"-D_LIBUNWIND_HIDE_SYMBOLS", "-fvisibility=hidden", "-fvisibility-inlines-hidden", "-fvisibility-global-new-delete=force-hidden"})
                compile.flags.push_back(flag);
        }
        recipe.compiles.push_back(std::move(compile));
    }

    std::vector<std::string> objects;
    for (const PieceCompile &compile : recipe.compiles)
        objects.push_back(compile.object);
    if (shared) {
        recipe.kind = "unwind-shared";
        std::string file = sharedUnwinderFile(target);
        std::vector<std::string> flags = {"-o", "@work@/" + file};
        recipe.outputs.push_back(file);
        if (target.isWindows) {
            std::string importLibrary = sharedUnwinderLinkFile(target);
            flags.push_back("-Wl,--out-implib,@work@/" + importLibrary);
            recipe.outputs.push_back(importLibrary);
        } else {
            flags.push_back("-Wl,-soname," + file);
        }
        if (!addSharedLink(context, target, flags, objects, SharedRuntime::Unwinder, recipe, error))
            return false;
    } else {
        recipe.archives.push_back({"libunwind.a", std::move(objects)});
        recipe.outputs.push_back("libunwind.a");
    }

    return runPiece(context.cache, recipe, options, entry, error);
}

extern const PieceFamily pieceFamily_unwind = {
    "unwind",
    &providesUnwind,
    &buildUnwind,
};
