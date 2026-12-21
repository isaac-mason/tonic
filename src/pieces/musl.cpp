#include "clang/Basic/Version.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/Path.h"

#include "pieces.h"
#include "pieces/registry.h"
#include "sysroot.h"
#include "target.h"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace {

bool endsWith(llvm::StringRef text, llvm::StringRef suffix) {
    return text.ends_with(suffix);
}

bool startsWith(llvm::StringRef text, llvm::StringRef prefix) {
    return text.starts_with(prefix);
}

std::string fileNameOf(const std::string &path) {
    return llvm::sys::path::filename(path).str();
}

bool readDirectory(const std::string &path, std::vector<std::string> &names, std::string &error) {
    std::error_code ec;
    llvm::sys::fs::directory_iterator iterator(path, ec, false);
    if (ec) {
        error = "read directory '" + path + "': " + ec.message();
        return false;
    }
    llvm::sys::fs::directory_iterator end;
    for (; iterator != end; iterator.increment(ec)) {
        if (ec) {
            error = "read directory '" + path + "': " + ec.message();
            return false;
        }
        names.push_back(iterator->path());
    }
    return true;
}

std::vector<std::string> commonFlags(const Target &target) {
    std::vector<std::string> flags;
    flags.push_back("-fno-PIE");
    flags.push_back("-fno-PIC");
    flags.push_back("-O2");
    if (target.arch == Arch::X86_64)
        flags.push_back("-mred-zone");
    flags.push_back("-fomit-frame-pointer");
    flags.push_back("-fno-stack-protector");
    flags.push_back("-ffunction-sections");
    flags.push_back("-fdata-sections");
    flags.push_back("-fasynchronous-unwind-tables");
    flags.push_back("-ffile-prefix-map=@root@=.");
    return flags;
}

std::vector<std::string> muslFlags(const Target &target, bool optimizeThree) {
    std::string arch = archName(target.arch);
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
        "@root@/libc/include/" + arch + "-linux-musl",
        "-I",
        "@root@/libc/include/generic-musl",
        optimizeThree ? "-O3" : "-Os",
        "-Qunused-arguments",
        "-w",
    };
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

        std::string archDirectory = muslRoot + "/" + directory + "/" + archName(target.arch);
        if (!llvm::sys::fs::is_directory(archDirectory))
            continue;
        std::vector<std::string> archEntries;
        if (!readDirectory(archDirectory, archEntries, error))
            return false;
        std::vector<std::string> arch;
        for (const std::string &entry : archEntries) {
            std::string extension = llvm::sys::path::extension(entry).str();
            if (llvm::sys::fs::is_regular_file(entry) &&
                (extension == ".c" || extension == ".s" || extension == ".S")) {
                arch.push_back(directory + "/" + archName(target.arch) + "/" + fileNameOf(entry));
                replaced.insert(directory + "/" + llvm::sys::path::stem(entry).str());
            }
        }
        std::sort(arch.begin(), arch.end());
        archSources.insert(archSources.end(), arch.begin(), arch.end());
    }

    for (const std::string &source : baseSources) {
        std::string stem = source.substr(0, source.size() - 2);
        if (!replaced.count(stem))
            selected.push_back(source);
    }
    selected.insert(selected.end(), archSources.begin(), archSources.end());
    return true;
}

} // namespace

bool providesMusl(const PieceRequest &request) {
    return request.target.name == "x86_64-linux-musl" && request.name == "libc.a" && !request.pic && !request.pie &&
           !request.dynamic;
}

bool buildMusl(const PieceContext &context, const PieceRequest &request, CacheEntry &entry, std::string &error) {
    const Target &target = request.target;
    std::string muslRoot = context.sysroot.library + "/libc/musl";
    std::vector<std::string> selected;
    if (!selectSources(muslRoot, target, selected, error))
        return false;

    PieceRecipe recipe;
    recipe.kind = "musl-libc-static";
    recipe.target = target.name;
    recipe.sourceRoot = context.sysroot.library;
    recipe.identity = "tonic " + clang::getClangFullVersion() + " " + TONIC_PIECE_IDENTITY;

    std::set<std::string> used;
    for (const std::string &source : selected) {
        bool optimizeThree = endsWith(source, ".c") &&
                             llvm::sys::path::parent_path(llvm::sys::path::parent_path(source)) == "src" &&
                             (startsWith(source, "src/string/") || startsWith(source, "src/internal/") ||
                              startsWith(source, "src/malloc/"));
        PieceCompile compile;
        compile.source = "@root@/libc/musl/" + source;
        compile.object = pieceObjectName(source, used);
        compile.flags = commonFlags(target);
        compile.flags.push_back("-fno-builtin");
        std::vector<std::string> flags = muslFlags(target, optimizeThree);
        compile.flags.insert(compile.flags.end(), flags.begin(), flags.end());
        recipe.compiles.push_back(std::move(compile));
    }

    PieceArchive archive;
    archive.name = "libc.a";
    for (const PieceCompile &compile : recipe.compiles)
        archive.objects.push_back(compile.object);
    recipe.archives.push_back(std::move(archive));
    recipe.outputs.push_back("libc.a");

    PieceRunnerOptions options;
    options.tonic = context.self;
    options.jobs = context.jobs < 1 ? 1 : context.jobs;
    return runPiece(context.cache, recipe, options, entry, error);
}

extern const PieceFamily pieceFamily_musl = {
    "musl",
    &providesMusl,
    &buildMusl,
};
