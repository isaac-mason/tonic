#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"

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

std::vector<std::string> muslFlags(const Target &target, bool optimizeThree) {
    std::string arch = muslArchName(target);
    std::vector<std::string> flags = {
        "-std=c99",
        "-ffreestanding",
        "-fexcess-precision=standard",
        "-frounding-math",
        "-ffp-contract=off",
        "-fno-strict-aliasing",
        "-Wa,--noexecstack",
        "-D_XOPEN_SOURCE=700",
        "-I",
        "@root@/libc/musl/arch/" + arch,
        "-I",
        "@root@/libc/musl/arch/generic",
        "-I",
        "@root@/libc/musl/src/include",
        "-I",
        "@root@/libc/musl/src/internal",
        "-I",
        "@root@/libc/musl/include",
        "-I",
        "@root@/libc/include/" + libcHeadersName(target),
        "-I",
        "@root@/libc/include/generic-musl",
        optimizeThree ? "-O3" : "-Os",
        "-Qunused-arguments",
        "-w",
    };
    if (target.arch == Arch::Thumb || target.arch == Arch::Thumbeb)
        flags.push_back("-mimplicit-it=always");
    return flags;
}

bool selectSources(const std::string &muslRoot, const Target &target, std::vector<std::string> &selected,
                   std::string &error) {
    std::vector<std::string> topEntries;
    if (!readDirectory(muslRoot + "/src", topEntries, error))
        return false;
    std::vector<std::string> sourceDirectories;
    for (const std::string &entry : topEntries) {
        if (llvm::sys::fs::is_directory(entry))
            sourceDirectories.push_back("src/" + fileNameOf(entry));
    }
    sourceDirectories.push_back("src/malloc/mallocng");
    if (usesMuslTime32(target))
        sourceDirectories.push_back("compat/time32");
    const std::string arch = muslArchName(target);
    std::sort(sourceDirectories.begin(), sourceDirectories.end());

    std::vector<std::string> baseSources;
    std::vector<std::string> archSources;
    std::set<std::string> replaced;
    for (const std::string &directory : sourceDirectories) {
        std::vector<std::string> directoryEntries;
        if (!readDirectory(muslRoot + "/" + directory, directoryEntries, error))
            return false;
        std::vector<std::string> base;
        for (const std::string &entry : directoryEntries) {
            if (llvm::sys::fs::is_regular_file(entry) &&
                llvm::sys::path::extension(entry) == ".c") {
                base.push_back(directory + "/" + fileNameOf(entry));
            }
        }
        std::sort(base.begin(), base.end());
        baseSources.insert(baseSources.end(), base.begin(), base.end());

        std::string archDirectory = muslRoot + "/" + directory + "/" + arch;
        if (!llvm::sys::fs::is_directory(archDirectory))
            continue;
        std::vector<std::string> archEntries;
        if (!readDirectory(archDirectory, archEntries, error))
            return false;
        std::vector<std::string> replacements;
        for (const std::string &entry : archEntries) {
            std::string extension = llvm::sys::path::extension(entry).str();
            if (llvm::sys::fs::is_regular_file(entry) &&
                (extension == ".c" || extension == ".s" || extension == ".S")) {
                replacements.push_back(directory + "/" + arch + "/" + fileNameOf(entry));
                replaced.insert(directory + "/" + llvm::sys::path::stem(entry).str());
            }
        }
        std::sort(replacements.begin(), replacements.end());
        archSources.insert(archSources.end(), replacements.begin(), replacements.end());
    }

    for (const std::string &source : baseSources) {
        std::string stem = source.substr(0, source.size() - 2);
        if (!replaced.count(stem))
            selected.push_back(source);
    }
    selected.insert(selected.end(), archSources.begin(), archSources.end());
    return true;
}

bool runMuslRecipe(const PieceContext &context, const PieceRecipe &recipe, CacheEntry &entry, std::string &error) {
    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

PieceRecipe muslRecipe(const PieceContext &context, const PieceRequest &request) {
    PieceRecipe recipe;
    recipe.kind = "musl-" + request.name;
    recipe.target = request.target.name;
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = pieceIdentity();
    return recipe;
}

bool buildMuslCrt(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    bool pic = request.name != "crt1.o";
    std::string stem = request.name.substr(0, request.name.size() - 2);
    PieceRecipe recipe = muslRecipe(context, request);
    PieceCompile compile;
    compile.source = "@root@/libc/musl/crt/" + stem + ".c";
    compile.object = "@work@/" + request.name;
    compile.flags = commonFlags(request.target, pic);
    compile.flags.push_back("-fno-builtin");
    std::vector<std::string> flags = muslFlags(request.target, false);
    compile.flags.insert(compile.flags.end(), flags.begin(), flags.end());
    compile.flags.push_back("-DCRT");
    recipe.compiles.push_back(std::move(compile));
    recipe.outputs.push_back(request.name);
    return runMuslRecipe(context, recipe, entry, error);
}

bool buildMuslArchive(const PieceContext &context, const PieceRequest &request, CacheEntry &entry,
                      std::string &error) {
    bool pic = request.name == "libc_pic.a";
    const Target &target = request.target;
    std::string muslRoot = context.sysroot.library + "/libc/musl";
    std::vector<std::string> selected;
    if (!selectSources(muslRoot, target, selected, error))
        return false;

    PieceRecipe recipe = muslRecipe(context, request);
    std::set<std::string> used;
    for (const std::string &source : selected) {
        bool optimizeThree = endsWith(source, ".c") &&
                             llvm::sys::path::parent_path(llvm::sys::path::parent_path(source)) == "src" &&
                             (startsWith(source, "src/string/") || startsWith(source, "src/internal/") ||
                              startsWith(source, "src/malloc/"));
        PieceCompile compile;
        compile.source = "@root@/libc/musl/" + source;
        compile.object = pieceObjectName(source, used);
        compile.flags = commonFlags(target, pic);
        compile.flags.push_back("-fno-builtin");
        std::vector<std::string> flags = muslFlags(target, optimizeThree);
        compile.flags.insert(compile.flags.end(), flags.begin(), flags.end());
        recipe.compiles.push_back(std::move(compile));
    }

    PieceArchive archive;
    archive.name = request.name;
    for (const PieceCompile &compile : recipe.compiles)
        archive.objects.push_back(compile.object);
    recipe.archives.push_back(std::move(archive));
    recipe.outputs.push_back(request.name);
    return runMuslRecipe(context, recipe, entry, error);
}

bool buildMuslStub(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    PieceRecipe recipe = muslRecipe(context, request);
    PieceCompile compile;
    compile.source = "@root@/libc/musl/libc.S";
    compile.object = "libc_so.o";
    compile.flags = commonFlags(target, true);
    if (pointerBits(target) == 64)
        compile.flags.push_back("-DPTR64");
    else if (usesMuslTime32(target))
        compile.flags.push_back("-DTIME32");
    compile.flags.push_back("-DARCH_" + muslArchName(target));
    compile.flags.push_back("-DFAMILY_" + muslFamilyName(target));
    recipe.compiles.push_back(std::move(compile));
    PieceCommand link;
    link.arguments = {"ld.lld", "-shared", "-soname", "libc.so", "-o", "@work@/libc.so", "@work@/obj/libc_so.o"};
    recipe.commands.push_back(std::move(link));
    recipe.outputs.push_back("libc.so");
    return runMuslRecipe(context, recipe, entry, error);
}

} // namespace

bool providesMusl(const PieceRequest &request) {
    if (request.target.libc != Libc::Musl)
        return false;
    return request.name == "crt1.o" || request.name == "rcrt1.o" || request.name == "Scrt1.o" ||
           request.name == "libc.a" || request.name == "libc_pic.a" || request.name == "libc.so";
}

bool buildMusl(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    if (request.name == "crt1.o" || request.name == "rcrt1.o" || request.name == "Scrt1.o")
        return buildMuslCrt(context, request, entry, error);
    if (request.name == "libc.a" || request.name == "libc_pic.a")
        return buildMuslArchive(context, request, entry, error);
    if (request.name == "libc.so")
        return buildMuslStub(context, request, entry, error);
    error = "unknown musl piece '" + request.name + "'";
    return false;
}

extern const PieceFamily pieceFamily_musl = {
    "musl",
    &providesMusl,
    &buildMusl,
};
