#include "glibc_stubs.h"

#include "glibc_symbols.h"
#include "pieces.h"
#include "pieces/common.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"

#include <string.h>
#include <algorithm>
#include <optional>
#include <utility>

namespace {

const uint64_t abilistsHeaderSize = 4096;

bool readGlibcData(const std::string &libc, const char *name, std::string &contents, std::string &error, std::optional<uint64_t> size = std::nullopt) {
    std::string path = libc + "/glibc/" + name;
    auto buffer = size ? llvm::MemoryBuffer::getFileSlice(path, *size, 0) : llvm::MemoryBuffer::getFile(path);
    if (!buffer) {
        error = "unable to read " + path;
        return false;
    }
    contents = (*buffer)->getBuffer().str();
    return true;
}

bool findGlibcTarget(const GlibcAbilists &abilists, Arch arch, size_t &target, std::string &error) {
    std::string name = std::string(archName(arch)) + "-linux-gnu";
    auto found = std::find(abilists.targets.begin(), abilists.targets.end(), name);
    if (found == abilists.targets.end()) {
        error = "glibc is not available for " + name;
        return false;
    }
    target = static_cast<size_t>(found - abilists.targets.begin());
    return true;
}

void emitSymbol(std::string &assembly, const GlibcSymbol &symbol, const std::vector<Version> &versions) {
    for (const auto &entry : symbol.sizes) {
        const Version &version = versions[entry.first];
        std::string local = symbol.name + "_" + versionText(version, '_');
        const char *at = !symbol.hidden && entry.first == symbol.sizes.rbegin()->first ? "@@" : "@";
        std::string symver = ".symver " + local + ", " + symbol.name + at + "GLIBC_" + versionText(version, '.') + ", remove\n";
        if (symbol.isObject) {
            std::string size = std::to_string(entry.second);
            assembly += ".balign 8\n.globl " + local + "\n.type " + local + ", %object\n.size " + local + ", " + size + "\n" + symver +
                        local + ": .fill " + size + ", 1, 0\n";
        } else {
            assembly += ".balign 8\n.globl " + local + "\n.type " + local + ", %function\n" + symver + local + ": .quad 0\n";
        }
    }
}

std::string generateAssembly(const GlibcAbilists &abilists, const std::vector<GlibcSymbol> &symbols, unsigned libraryIndex) {
    std::string assembly = ".text\n";
    for (const GlibcSymbol &symbol : symbols) {
        if (symbol.library == libraryIndex && !symbol.isObject) emitSymbol(assembly, symbol, abilists.versions);
    }
    assembly += ".rodata\n";
    if (abilists.libraries[libraryIndex] == "c") {
        assembly += ".balign 8\n.weak _IO_stdin_used\n.quad _IO_stdin_used\n";
    }
    assembly += ".data\n";
    for (const GlibcSymbol &symbol : symbols) {
        if (symbol.library == libraryIndex && symbol.isObject) emitSymbol(assembly, symbol, abilists.versions);
    }
    return assembly;
}

}

bool chooseGlibcVersion(const std::string &libc, Target &target, bool usesHost, std::string &error) {
    if (compareVersions(target.glibc, defaultGlibcVersion) == 0) {
        return true;
    }
    std::string contents;
    GlibcAbilists abilists;
    if (!readGlibcData(libc, "abilists", contents, error, abilistsHeaderSize)) {
        return false;
    }
    if (!readGlibcAbilists(std::move(contents), abilists, error) &&
        (!readGlibcData(libc, "abilists", contents, error) || !readGlibcAbilists(std::move(contents), abilists, error))) {
        return false;
    }
    const Version oldest = target.arch == Arch::Aarch64 ? Version{2, 17, 0} : Version{2, 2, 5};
    const Version newest = abilists.versions.back();
    if (usesHost && compareVersions(target.glibc, newest) > 0) {
        target.glibc = newest;
    }
    auto matches = [&](const Version &version) { return compareVersions(version, target.glibc) == 0; };
    if (compareVersions(target.glibc, oldest) < 0 || std::none_of(abilists.versions.begin(), abilists.versions.end(), matches)) {
        error = "glibc " + versionText(target.glibc, '.') + " is not supported for " + target.name + "; the supported versions are " +
                versionText(oldest, '.') + " to " + versionText(newest, '.');
        return false;
    }
    return true;
}

bool generateGlibcStubs(PieceSession &session, const Target &target, const Sysroot &sysroot, const std::string &compiler, const std::string &, std::vector<std::string> &outputs, std::string &error) {
    std::string contents;
    std::string changeContents;
    GlibcAbilists abilists;
    std::vector<GlibcChange> changes;
    size_t targetIndex;
    Target checked = target;
    if (!chooseGlibcVersion(sysroot.libc, checked, false, error) || !readGlibcData(sysroot.libc, "abilists", contents, error) ||
        !readGlibcData(sysroot.libc, "symbol-changes", changeContents, error) || !readGlibcAbilists(contents, abilists, error) ||
        !readGlibcChanges(changeContents, abilists, changes, error) || !findGlibcTarget(abilists, target.arch, targetIndex, error)) {
        return false;
    }
    std::vector<std::string> names;
    for (const GlibcLibrary &library : glibcLibraries) {
        if (!isGlibcLibraryMerged(library, target.glibc)) {
            names.push_back("lib" + std::string(library.name) + ".so");
        }
    }
    if (session.dryRun) {
        outputs = names;
        return true;
    }
    unsigned targetVersionIndex = 0;
    while (targetVersionIndex < abilists.versions.size() && compareVersions(abilists.versions[targetVersionIndex], target.glibc) != 0) {
        targetVersionIndex++;
    }
    if (targetVersionIndex == abilists.versions.size()) {
        error = "glibc abilists does not list glibc " + versionText(target.glibc, '.');
        return false;
    }

    std::string versionMap;
    for (size_t i = 0; i <= targetVersionIndex; i++) {
        versionMap += "GLIBC_" + versionText(abilists.versions[i], '.') + " { };\n";
    }

    std::vector<CacheInput> inputs;
    inputs.push_back(CacheInput::string(pieceIdentity()));
    inputs.push_back(CacheInput::string(target.name));
    inputs.push_back(CacheInput::string(std::to_string(target.glibc.major) + "." + std::to_string(target.glibc.minor) + "." +
                                        std::to_string(target.glibc.patch)));
    inputs.push_back(CacheInput::fixedBytes(contents));
    inputs.push_back(CacheInput::fixedBytes(changeContents));

    if (!openPieceCache(session, sysroot, error)) {
        error = target.name + ": failed to build glibc stubs: " + error;
        return false;
    }

    CacheEntry entry;
    std::string buildError;
    auto builder = [&](const std::string &workDirectory, CacheBuildResult &result, std::string &buildError) {
        std::string mapPath = workDirectory + "/all.map";
        if (!writeFile(mapPath, versionMap, buildError)) {
            return false;
        }

        std::vector<GlibcSymbol> symbols;
        if (!listGlibcSymbols(abilists, targetIndex, targetVersionIndex, symbols, buildError)) {
            return false;
        }
        applyGlibcChanges(abilists, changes, targetIndex, targetVersionIndex, symbols);

        for (unsigned index = 0; index < glibcLibraries.size(); index++) {
            const GlibcLibrary &library = glibcLibraries[index];
            if (isGlibcLibraryMerged(library, target.glibc)) {
                continue;
            }
            std::string assembly = generateAssembly(abilists, symbols, index);
            std::string assemblyPath = workDirectory + "/" + library.name + ".s";
            std::string objectPath = workDirectory + "/" + library.name + ".o";
            if (!writeFile(assemblyPath, assembly, buildError)) {
                return false;
            }
            if (!runPieceTool(compiler, {"cc", "-target", target.name, "-c", assemblyPath, "-o", objectPath}, objectPath, buildError)) {
                return false;
            }
            std::string soname = strcmp(library.name, "ld") == 0 ? dynamicLinkerFileName(target)
                                                                 : "lib" + std::string(library.name) + ".so." + std::to_string(library.sover);
            std::string libraryName = "lib" + std::string(library.name) + ".so";
            std::string sharedPath = workDirectory + "/" + libraryName;
            if (!runPieceTool(compiler,
                              {"ld.lld", "-shared", "-soname", soname, "--version-script", mapPath, "--no-undefined-version", "-z",
                               "notext", "--build-id=none", "-o", sharedPath, objectPath},
                              sharedPath, buildError)) {
                return false;
            }
            llvm::sys::fs::remove(assemblyPath);
            llvm::sys::fs::remove(objectPath);
            result.outputs.push_back(libraryName);
        }
        llvm::sys::fs::remove(mapPath);
        return true;
    };

    if (!session.cache.getOrBuild(inputs, builder, entry, buildError)) {
        error = target.name + ": failed to build glibc stubs: " + buildError;
        return false;
    }
    entry.lock.release();

    for (const std::string &name : names) {
        outputs.push_back(entry.path(name));
    }
    return true;
}
