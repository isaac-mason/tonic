#include "llvm/Support/MemoryBuffer.h"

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

bool readSourceList(const std::string &path, std::vector<std::string> &names, std::string &error) {
    auto buffer = llvm::MemoryBuffer::getFile(path);
    if (!buffer) {
        error = "read source list '" + path + "': " + buffer.getError().message();
        return false;
    }
    llvm::StringRef text = buffer->get()->getBuffer();
    while (!text.empty()) {
        size_t newline = text.find('\n');
        llvm::StringRef line = newline == llvm::StringRef::npos ? text : text.substr(0, newline);
        line = line.trim();
        if (!line.empty())
            names.push_back(line.str());
        if (newline == llvm::StringRef::npos)
            break;
        text = text.drop_front(newline + 1);
    }
    return true;
}

bool readSourceLists(const std::string &root, std::initializer_list<const char *> lists, std::vector<std::string> &names,
                     std::string &error) {
    for (const char *list : lists) {
        if (!readSourceList(root + "/" + list, names, error))
            return false;
    }
    return true;
}

std::vector<std::string> runtimeFlags(const Target &target) {
    std::vector<std::string> flags = commonFlags(target, true);
    flags.push_back("-ffile-prefix-map=@root@/llvm=llvm-project");
    for (const char *flag : {"-std=c++17", "-fno-rtti", "-fno-exceptions", "-fno-builtin", "-funwind-tables",
                             "-fvisibility=hidden", "-fvisibility-inlines-hidden", "-fno-lto", "-w", "-DNDEBUG",
                             "-DHAVE_RPC_XDR_H=0", "-nostdinc++"})
        flags.push_back(flag);
    if (target.os == Os::Windows)
        flags.push_back("-fms-extensions");
    for (const char *directory : {"@root@/llvm/compiler-rt/lib/", "@root@/llvm/compiler-rt/lib/tsan/rtl",
                                  "@root@/llvm/compiler-rt/lib/sanitizer_common",
                                  "@root@/llvm/compiler-rt/lib/interception"}) {
        flags.push_back("-I");
        flags.push_back(directory);
    }
    return flags;
}

std::string recipeTarget(const Target &target) {
    return target.os == Os::Macos ? target.name + ".11.0" : target.name;
}

bool runRecipe(const PieceContext &context, PieceRecipe &recipe, CacheEntry &entry, std::string &error) {
    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

void addCompiles(const std::string &listRoot, const std::vector<std::string> &names, const std::vector<std::string> &flags,
                 PieceRecipe &recipe, std::vector<std::string> &objects, std::set<std::string> &used) {
    for (const std::string &name : names) {
        PieceCompile compile;
        compile.source = "@root@/llvm/compiler-rt/lib/" + name;
        compile.object = pieceObjectName(compile.source, used);
        compile.flags = flags;
        if (endsWith(name, ".S")) {
            compile.flags.erase(std::remove_if(compile.flags.begin(), compile.flags.end(),
                                               [](const std::string &flag) { return startsWith(flag, "-std="); }),
                                compile.flags.end());
        }
        objects.push_back(compile.object);
        recipe.compiles.push_back(std::move(compile));
    }
}

bool buildArchive(const PieceContext &context, const PieceRequest &request, const std::vector<std::string> &names,
                  const std::vector<std::string> &flags, CacheEntry &entry, std::string &error) {
    PieceRecipe recipe;
    recipe.kind = "asan-" + request.name;
    recipe.target = recipeTarget(request.target);
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    std::set<std::string> used;
    std::vector<std::string> objects;
    addCompiles(context.sysroot.library + "/pieces", names, flags, recipe, objects, used);

    PieceArchive archive;
    archive.name = request.name;
    archive.objects = std::move(objects);
    recipe.archives.push_back(std::move(archive));
    recipe.outputs.push_back(request.name);
    return runRecipe(context, recipe, entry, error);
}

bool buildDarwin(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    const std::string listRoot = context.sysroot.library + "/pieces";
    std::vector<std::string> mainNames;
    if (!readSourceLists(listRoot, {"asan-sources.txt", "sanitizer-common-sources.txt", "sanitizer-coverage-sources.txt",
                                    "lsan-sources.txt", "ubsan-sources.txt"},
                         mainNames, error))
        return false;
    std::vector<std::string> cxxNames;
    if (!readSourceList(listRoot + "/asan-cxx-sources.txt", cxxNames, error))
        return false;

    PieceRecipe recipe;
    recipe.kind = "asan-" + request.name;
    recipe.target = recipeTarget(target);
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    std::vector<std::string> flags = runtimeFlags(target);
    flags.push_back("-DASAN_DYNAMIC=1");
    flags.push_back("-ftls-model=initial-exec");

    std::set<std::string> used;
    std::vector<std::string> mainObjects;
    std::vector<std::string> cxxObjects;
    addCompiles(listRoot, mainNames, flags, recipe, mainObjects, used);
    addCompiles(listRoot, cxxNames, flags, recipe, cxxObjects, used);

    std::string cxxabiPath;
    std::string cxxPath;
    if (!resolvePiece(context.session, context.sysroot, PieceRequest{"libc++abi.a", target, true, false, true}, cxxabiPath, error))
        return false;
    if (!resolvePiece(context.session, context.sysroot, PieceRequest{"libc++.a", target, true, false, true}, cxxPath, error))
        return false;
    recipe.dependencies.push_back({"libcxxabi", cxxabiPath});
    recipe.dependencies.push_back({"libcxx", cxxPath});

    std::string output = "libclang_rt.asan_osx_dynamic.dylib";
    PieceCommand command;
    command.arguments = {"cc", "-target", recipe.target, "-shared", "-o", "@work@/" + output,
                         "-Wl,-install_name,@rpath/" + output, "-Wl,-undefined,dynamic_lookup", "-Wl,-headerpad,32"};
    for (const std::string &object : mainObjects)
        command.arguments.push_back("@work@/obj/" + object);
    for (const std::string &object : cxxObjects)
        command.arguments.push_back("@work@/obj/" + object);
    command.arguments.push_back("@libcxxabi@");
    command.arguments.push_back("@libcxx@");
    recipe.commands.push_back(std::move(command));
    recipe.outputs.push_back(output);
    return runRecipe(context, recipe, entry, error);
}

bool buildWindowsDynamic(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    const std::string listRoot = context.sysroot.library + "/pieces";
    std::vector<std::string> names;
    if (!readSourceLists(listRoot, {"asan-sources.txt", "asan-cxx-sources.txt", "sanitizer-common-sources.txt",
                                    "sanitizer-coverage-sources.txt", "lsan-sources.txt", "ubsan-sources.txt"},
                         names, error))
        return false;

    PieceRecipe recipe;
    recipe.kind = std::string("asan-libclang_rt.asan_dynamic-") + archName(target.arch);
    recipe.target = recipeTarget(target);
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    std::set<std::string> used;
    std::vector<std::string> objects;
    std::vector<std::string> flags = runtimeFlags(target);
    flags.push_back("-DASAN_DYNAMIC=1");
    flags.push_back("-DINTERCEPTION_DYNAMIC_CRT");
    addCompiles(listRoot, names, flags, recipe, objects, used);

    std::string cxxabiPath;
    std::string cxxPath;
    std::string unwindPath;
    if (!resolvePiece(context.session, context.sysroot, PieceRequest{"libc++abi.a", target, true, false, true}, cxxabiPath, error))
        return false;
    if (!resolvePiece(context.session, context.sysroot, PieceRequest{"libc++.a", target, true, false, true}, cxxPath, error))
        return false;
    if (!resolvePiece(context.session, context.sysroot, PieceRequest{"libunwind.a", target, true, false, true}, unwindPath, error))
        return false;
    recipe.dependencies.push_back({"libcxxabi", cxxabiPath});
    recipe.dependencies.push_back({"libcxx", cxxPath});
    recipe.dependencies.push_back({"libunwind", unwindPath});

    std::string dynamicName = std::string("libclang_rt.asan_dynamic-") + archName(target.arch);
    std::string dll = dynamicName + ".dll";
    std::string importLibrary = dynamicName + ".dll.a";
    PieceCommand command;
    command.arguments = {"cc", "-target", recipe.target, "-shared", "-o", "@work@/" + dll,
                         "-Wl,--out-implib,@work@/" + importLibrary, "-Wl,/nodefaultlib:synchronization.lib",
                         "-lpsapi", "-ladvapi32", "-lsynchronization"};
    for (const std::string &object : objects)
        command.arguments.push_back("@work@/obj/" + object);
    command.arguments.push_back("@libcxxabi@");
    command.arguments.push_back("@libcxx@");
    command.arguments.push_back("@libunwind@");
    recipe.commands.push_back(std::move(command));
    recipe.outputs.push_back(dll);
    recipe.outputs.push_back(importLibrary);
    return runRecipe(context, recipe, entry, error);
}

bool buildWindowsThunk(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    const std::string listRoot = context.sysroot.library + "/pieces";
    std::vector<std::string> asanThunkNames;
    if (!readSourceList(listRoot + "/asan-thunk-sources.txt", asanThunkNames, error))
        return false;
    std::vector<std::string> sanitizerThunkNames;
    if (!readSourceList(listRoot + "/sanitizer-thunk-sources.txt", sanitizerThunkNames, error))
        return false;

    PieceRecipe recipe;
    recipe.kind = std::string("asan-libclang_rt.asan_dynamic_runtime_thunk-") + archName(target.arch);
    recipe.target = recipeTarget(target);
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();

    std::set<std::string> used;
    for (const char *list : {"asan-sources.txt", "asan-cxx-sources.txt", "sanitizer-common-sources.txt",
                             "sanitizer-coverage-sources.txt", "lsan-sources.txt", "ubsan-sources.txt"}) {
        std::vector<std::string> names;
        if (!readSourceList(listRoot + "/" + list, names, error))
            return false;
        for (const std::string &name : names)
            pieceObjectName("@root@/llvm/compiler-rt/lib/" + name, used);
    }
    std::vector<std::string> thunkObjects;
    std::vector<std::string> flags = runtimeFlags(target);
    flags.push_back("-DSANITIZER_DYNAMIC_RUNTIME_THUNK");
    addCompiles(listRoot, asanThunkNames, flags, recipe, thunkObjects, used);
    flags.push_back("-DSANITIZER_STATIC_RUNTIME_THUNK");
    addCompiles(listRoot, sanitizerThunkNames, flags, recipe, thunkObjects, used);

    std::string thunk = std::string("libclang_rt.asan_dynamic_runtime_thunk-") + archName(target.arch) + ".a";
    PieceArchive archive;
    archive.name = thunk;
    archive.objects = std::move(thunkObjects);
    recipe.archives.push_back(std::move(archive));
    recipe.outputs.push_back(thunk);
    return runRecipe(context, recipe, entry, error);
}

} // namespace

bool providesAsan(const PieceRequest &request) {
    const Target &target = request.target;
    if (target.os == Os::Linux && (target.libc == Libc::Musl || target.libc == Libc::Glibc) &&
        (target.arch == Arch::X86_64 || target.arch == Arch::Aarch64))
        return request.name == "libclang_rt.asan_static.a" || request.name == "libclang_rt.asan.a" ||
               request.name == "libclang_rt.asan_cxx.a";
    if (target.os == Os::Macos && target.libc == Libc::Darwin &&
        (target.arch == Arch::X86_64 || target.arch == Arch::Aarch64))
        return request.name == "libclang_rt.asan_osx_dynamic.dylib";
    if (target.os == Os::Windows && target.libc == Libc::Mingw && target.arch == Arch::X86_64) {
        std::string dynamicName = std::string("libclang_rt.asan_dynamic-") + archName(target.arch);
        return request.name == dynamicName + ".dll" || request.name == dynamicName + ".dll.a" ||
               request.name == std::string("libclang_rt.asan_dynamic_runtime_thunk-") + archName(target.arch) + ".a";
    }
    return false;
}

bool buildAsan(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    if (target.os == Os::Macos)
        return buildDarwin(context, request, entry, error);
    if (target.os == Os::Windows) {
        std::string thunk = std::string("libclang_rt.asan_dynamic_runtime_thunk-") + archName(target.arch) + ".a";
        if (request.name == thunk)
            return buildWindowsThunk(context, request, entry, error);
        return buildWindowsDynamic(context, request, entry, error);
    }

    const std::string listRoot = context.sysroot.library + "/pieces";
    std::vector<std::string> flags = runtimeFlags(target);
    if (request.name == "libclang_rt.asan_cxx.a") {
        std::vector<std::string> cxxNames;
        if (!readSourceList(listRoot + "/asan-cxx-sources.txt", cxxNames, error))
            return false;
        return buildArchive(context, request, cxxNames, flags, entry, error);
    }
    if (request.name == "libclang_rt.asan_static.a") {
        std::vector<std::string> staticNames;
        if (!readSourceList(listRoot + "/asan-static-sources.txt", staticNames, error))
            return false;
        if (target.arch == Arch::X86_64)
            staticNames.push_back("asan/asan_rtl_x86_64.S");
        return buildArchive(context, request, staticNames, flags, entry, error);
    }
    std::vector<std::string> names;
    if (!readSourceLists(listRoot, {"asan-sources.txt", "sanitizer-common-sources.txt", "sanitizer-coverage-sources.txt",
                                    "lsan-sources.txt", "ubsan-sources.txt"},
                         names, error))
        return false;
    std::vector<std::string> preinit;
    if (!readSourceList(listRoot + "/asan-preinit-sources.txt", preinit, error))
        return false;
    names.insert(names.end(), preinit.begin(), preinit.end());
    names.push_back("asan/asan_interceptors_vfork.S");
    return buildArchive(context, request, names, flags, entry, error);
}

extern const PieceFamily pieceFamily_asan = {
    "asan",
    &providesAsan,
    &buildAsan,
};
