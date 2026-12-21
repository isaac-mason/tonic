#include "glibc_stubs.h"

#include "driver.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"

#include <stdint.h>
#include <string.h>
#include <algorithm>
#include <set>

namespace {

struct Library {
    const char *name;
    unsigned sover;
    bool removed;
    Version removedIn;
};

const Library libraries[] = {
    {"m", 6, false, {0, 0, 0}},
    {"c", 6, false, {0, 0, 0}},
    {"ld", 2, false, {0, 0, 0}},
    {"resolv", 2, false, {0, 0, 0}},
    {"pthread", 0, true, {2, 34, 0}},
    {"dl", 2, true, {2, 34, 0}},
    {"rt", 1, true, {2, 34, 0}},
    {"util", 1, true, {2, 34, 0}},
};

int compareVersions(const Version &a, const Version &b) {
    if (a.major != b.major) return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor) return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch) return a.patch < b.patch ? -1 : 1;
    return 0;
}

struct Reader {
    const uint8_t *data;
    size_t size;
    size_t position;
    bool failed;

    uint8_t byte() {
        if (position >= size) {
            failed = true;
            return 0;
        }
        return data[position++];
    }

    uint16_t u16() {
        unsigned low = byte();
        unsigned high = byte();
        return static_cast<uint16_t>(low | (high << 8));
    }

    unsigned __int128 leb128() {
        unsigned __int128 result = 0;
        unsigned shift = 0;
        while (true) {
            uint8_t value = byte();
            if (failed) return 0;
            if (shift < 128) {
                result |= static_cast<unsigned __int128>(value & 0x7f) << shift;
            }
            shift += 7;
            if ((value & 0x80) == 0) return result;
        }
    }

    std::string cString() {
        std::string text;
        while (true) {
            uint8_t value = byte();
            if (failed || value == 0) return text;
            text.push_back(static_cast<char>(value));
        }
    }
};

struct Metadata {
    std::vector<Version> versions;
    std::vector<std::string> targets;
    size_t inclusionsOffset;
};

bool loadMetadata(const std::string &contents, Metadata &metadata, std::string &error) {
    Reader reader{reinterpret_cast<const uint8_t *>(contents.data()), contents.size(), 0, false};
    unsigned libraryCount = reader.byte();
    for (unsigned i = 0; i < libraryCount; i++) {
        std::string name = reader.cString();
        if (i >= sizeof libraries / sizeof libraries[0] || name != libraries[i].name) {
            error = "glibc abilists: invalid library name or index (" + std::to_string(i) + "): '" + name + "'";
            return false;
        }
    }
    unsigned versionCount = reader.byte();
    for (unsigned i = 0; i < versionCount; i++) {
        Version version;
        version.major = reader.byte();
        version.minor = reader.byte();
        version.patch = reader.byte();
        metadata.versions.push_back(version);
    }
    unsigned targetCount = reader.byte();
    for (unsigned i = 0; i < targetCount; i++) {
        metadata.targets.push_back(reader.cString());
    }
    if (reader.failed) {
        error = "glibc abilists is truncated";
        return false;
    }
    metadata.inclusionsOffset = reader.position;
    return true;
}

std::string versionSuffix(const Version &version, char separator) {
    std::string text = std::to_string(version.major) + separator + std::to_string(version.minor);
    if (version.patch != 0) {
        text += std::string(1, separator) + std::to_string(version.patch);
    }
    return text;
}

struct Symbol {
    std::string name;
    std::vector<unsigned> versions;
};

void emitSymbolVersions(std::string &assembly, const std::string &symbolName, const std::vector<unsigned> &versionIndexes,
                        const std::vector<Version> &allVersions, bool isObject, const std::vector<uint16_t> &sizes) {
    if (versionIndexes.empty()) {
        return;
    }
    unsigned chosenDefault = 255;
    for (unsigned index : versionIndexes) {
        if (chosenDefault == 255 || index > chosenDefault) {
            chosenDefault = index;
        }
    }
    std::set<unsigned> written;
    for (unsigned index : versionIndexes) {
        const Version &version = allVersions[index];
        unsigned key = version.major * 65536 + version.minor * 256 + version.patch;
        if (!written.insert(key).second) {
            continue;
        }
        std::string symbolPlusVersion = symbolName + "_" + versionSuffix(version, '_');
        const char *at = (chosenDefault != 255 && index == chosenDefault) ? "@@" : "@";
        std::string symver = ".symver " + symbolPlusVersion + ", " + symbolName + at + "GLIBC_" + versionSuffix(version, '.') + ", remove\n";
        if (isObject) {
            unsigned size = sizes[index];
            assembly += ".balign 8\n.globl " + symbolPlusVersion + "\n.type " + symbolPlusVersion + ", %object\n.size " +
                        symbolPlusVersion + ", " + std::to_string(size) + "\n" + symver + symbolPlusVersion + ": .fill " +
                        std::to_string(size) + ", 1, 0\n";
        } else {
            assembly += ".balign 8\n.globl " + symbolPlusVersion + "\n.type " + symbolPlusVersion + ", %function\n" + symver +
                        symbolPlusVersion + ": .quad 0\n";
        }
    }
}

bool generateAssembly(const std::string &contents, const Metadata &metadata, unsigned libraryIndex, const Library &library,
                      size_t targetIndex, unsigned targetVersionIndex, std::string &assembly, std::string &error) {
    Reader reader{reinterpret_cast<const uint8_t *>(contents.data()), contents.size(), metadata.inclusionsOffset, false};
    assembly = ".text\n";

    for (int pass = 0; pass < 2; pass++) {
        bool isObject = pass == 1;
        if (isObject) {
            assembly += ".rodata\n";
            if (strcmp(library.name, "c") == 0) {
                assembly += ".balign 8\n.globl _IO_stdin_used\n.quad _IO_stdin_used\n";
            }
            assembly += ".data\n";
        }
        unsigned inclusionCount = reader.u16();
        std::vector<uint16_t> sizes(metadata.versions.size(), 0);
        bool havePending = false;
        std::string symbolName;
        std::vector<unsigned> symbolVersions;

        for (unsigned i = 0; i < inclusionCount; i++) {
            if (!havePending) {
                symbolName = reader.cString();
                symbolVersions.clear();
                havePending = true;
            }
            unsigned __int128 targets = reader.leb128();
            unsigned size = 0;
            if (isObject) {
                size = static_cast<unsigned>(reader.leb128());
            }
            unsigned libraryByte = reader.byte();
            bool terminal = (libraryByte & 0x80) != 0;
            libraryByte &= 0x7f;
            bool applies = libraryByte == libraryIndex && ((targets >> targetIndex) & 1) != 0;

            while (true) {
                uint8_t value = reader.byte();
                if (reader.failed) {
                    error = "glibc abilists is truncated";
                    return false;
                }
                bool last = (value & 0x80) != 0;
                unsigned versionIndex = value & 0x7f;
                if (applies && versionIndex <= targetVersionIndex) {
                    symbolVersions.push_back(versionIndex);
                    if (isObject) {
                        sizes[versionIndex] = static_cast<uint16_t>(size);
                    }
                }
                if (last) break;
            }

            if (!terminal) continue;
            havePending = false;
            emitSymbolVersions(assembly, symbolName, symbolVersions, metadata.versions, isObject, sizes);
        }
        if (reader.failed) {
            error = "glibc abilists is truncated";
            return false;
        }
    }
    return true;
}

}

bool generateGlibcStubs(PieceSession &session, const Target &target, const Sysroot &sysroot, const std::string &compiler, const std::string &, std::vector<std::string> &outputs, std::string &error) {
    auto buffer = llvm::MemoryBuffer::getFile(sysroot.libc + "/glibc/abilists");
    if (!buffer) {
        error = "unable to read " + sysroot.libc + "/glibc/abilists";
        return false;
    }
    std::string contents = (*buffer)->getBuffer().str();
    Metadata metadata;
    if (!loadMetadata(contents, metadata, error)) {
        return false;
    }

    std::string targetName = std::string(archName(target.arch)) + "-linux-gnu";
    size_t targetIndex = metadata.targets.size();
    for (size_t i = 0; i < metadata.targets.size(); i++) {
        if (metadata.targets[i] == targetName) {
            targetIndex = i;
        }
    }
    if (targetIndex == metadata.targets.size()) {
        error = "glibc is not available for " + targetName;
        return false;
    }

    size_t targetVersionIndex = metadata.versions.size();
    for (size_t i = 0; i < metadata.versions.size(); i++) {
        int order = compareVersions(metadata.versions[i], target.glibc);
        if (order == 0) {
            targetVersionIndex = i;
            break;
        }
        if (order > 0) {
            error = "invalid target glibc version " + versionSuffix(target.glibc, '.');
            return false;
        }
    }
    if (targetVersionIndex == metadata.versions.size()) {
        targetVersionIndex = metadata.versions.size() - 1;
    }

    std::string versionMap;
    for (size_t i = 0; i <= targetVersionIndex; i++) {
        versionMap += "GLIBC_" + versionSuffix(metadata.versions[i], '.') + " { };\n";
    }

    std::vector<CacheInput> inputs;
    inputs.push_back(CacheInput::string(pieceIdentity()));
    inputs.push_back(CacheInput::string(target.name));
    inputs.push_back(CacheInput::string(std::to_string(target.glibc.major) + "." + std::to_string(target.glibc.minor) + "." +
                                        std::to_string(target.glibc.patch)));
    inputs.push_back(CacheInput::fixedBytes(contents));

    if (!session.cacheOpened) {
        if (!session.cache.open("", error)) {
            error = target.name + ": failed to build glibc stubs: " + error;
            return false;
        }
        session.cacheOpened = true;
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

        for (unsigned index = 0; index < sizeof libraries / sizeof libraries[0]; index++) {
            const Library &library = libraries[index];
            if (library.removed && compareVersions(target.glibc, library.removedIn) >= 0) {
                continue;
            }
            std::string assembly;
            if (!generateAssembly(contents, metadata, index, library, targetIndex,
                                  static_cast<unsigned>(targetVersionIndex), assembly, buildError)) {
                return false;
            }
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
    session.entries.push_back(std::move(entry));

    for (unsigned index = 0; index < sizeof libraries / sizeof libraries[0]; index++) {
        const Library &library = libraries[index];
        if (library.removed && compareVersions(target.glibc, library.removedIn) >= 0) {
            continue;
        }
        outputs.push_back(session.entries.back().path("lib" + std::string(library.name) + ".so." + std::to_string(library.sover)));
    }
    return true;
}
