#include "glibc_stubs.h"

#include "driver.h"
#include "glibc_symbols.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"

#include <string.h>
#include <algorithm>
#include <utility>

namespace {

bool readGlibcData(const std::string &libc, const char *name, std::string &contents, std::string &error) {
    std::string path = libc + "/glibc/" + name;
    auto buffer = llvm::MemoryBuffer::getFile(path);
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

bool supportedGlibcVersions(const std::string &libc, Arch arch, std::vector<Version> &versions, std::string &error) {
    std::string contents;
    GlibcAbilists abilists;
    size_t target;
    std::vector<GlibcSymbol> symbols;
    if (!readGlibcData(libc, "abilists", contents, error) || !readGlibcAbilists(std::move(contents), abilists, error) ||
        !findGlibcTarget(abilists, arch, target, error) ||
        !listGlibcSymbols(abilists, target, static_cast<unsigned>(abilists.versions.size() - 1), symbols, error)) {
        return false;
    }
    unsigned oldest = static_cast<unsigned>(abilists.versions.size() - 1);
    for (const GlibcSymbol &symbol : symbols) {
        oldest = std::min(oldest, symbol.sizes.begin()->first);
    }
    versions.assign(abilists.versions.begin() + oldest, abilists.versions.end());
    return true;
}

bool checkGlibcVersion(const std::string &libc, const Target &target, std::string &error) {
    if (compareVersions(target.glibc, defaultGlibcVersion) == 0) {
        return true;
    }
    std::vector<Version> versions;
    if (!supportedGlibcVersions(libc, target.arch, versions, error)) {
        return false;
    }
    auto matches = [&](const Version &version) { return compareVersions(version, target.glibc) == 0; };
    if (std::none_of(versions.begin(), versions.end(), matches)) {
        error = "glibc " + versionText(target.glibc, '.') + " is not supported for " + target.name + "; the supported versions are " +
                versionText(versions.front(), '.') + " to " + versionText(versions.back(), '.');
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
    if (!checkGlibcVersion(sysroot.libc, target, error) || !readGlibcData(sysroot.libc, "abilists", contents, error) ||
        !readGlibcData(sysroot.libc, "symbol-changes", changeContents, error) || !readGlibcAbilists(contents, abilists, error) ||
        !readGlibcChanges(changeContents, abilists, changes, error) || !findGlibcTarget(abilists, target.arch, targetIndex, error)) {
        return false;
    }
    std::vector<std::string> names;
    for (const GlibcLibrary &library : glibcLibraries) {
        if (!isGlibcLibraryMerged(library, target.glibc)) {
            names.push_back("lib" + std::string(library.name) + ".so." + std::to_string(library.sover));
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
        {
            std::error_code writeError;
            llvm::raw_fd_ostream map(mapPath, writeError);
            if (writeError) {
                buildError = "unable to write " + mapPath;
                return false;
            }
            map << versionMap;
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
            {
                std::error_code writeError;
                llvm::raw_fd_ostream file(assemblyPath, writeError);
                if (writeError) {
                    buildError = "unable to write " + assemblyPath;
                    return false;
                }
                file << assembly;
            }
            if (runCompiler(compiler, {"-target", target.name, "-c", assemblyPath, "-o", objectPath}) != 0) {
                buildError = "unable to assemble the glibc stub for lib" + std::string(library.name);
                return false;
            }
            std::string soname = strcmp(library.name, "ld") == 0 ? dynamicLinkerFileName(target)
                                                                 : "lib" + std::string(library.name) + ".so." + std::to_string(library.sover);
            std::string libraryName = "lib" + std::string(library.name) + ".so." + std::to_string(library.sover);
            std::string sharedPath = workDirectory + "/" + libraryName;
            if (runLinker(LinkerFlavor::Elf,
                          {"-shared", "-soname", soname, "--version-script", mapPath, "--no-undefined-version", "-z", "notext",
                           "--build-id=none", "-o", sharedPath, objectPath}) != 0) {
                buildError = "unable to link lib" + std::string(library.name) + ".so";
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
