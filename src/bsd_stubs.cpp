#include "bsd_stubs.h"

#include "pieces.h"
#include "pieces/common.h"
#include "target_names.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"

#include <cstdint>
#include <map>

namespace {

struct Abilists {
    std::string contents;
    std::vector<std::string> libraries;
    std::vector<Version> versions;
    std::vector<std::string> targets;
    size_t inclusions = 0;
};

struct Reader {
    const std::string &data;
    size_t position;
    bool failed;

    uint8_t byte() {
        if (position >= data.size()) {
            failed = true;
            return 0;
        }
        return static_cast<uint8_t>(data[position++]);
    }

    uint64_t leb128() {
        uint64_t value = 0;
        for (unsigned shift = 0;; shift += 7) {
            uint8_t part = byte();
            if (shift < 64)
                value |= static_cast<uint64_t>(part & 0x7f) << shift;
            if (failed || !(part & 0x80))
                return value;
        }
    }

    std::string text() {
        std::string value;
        for (uint8_t part = byte(); part && !failed; part = byte())
            value.push_back(static_cast<char>(part));
        return value;
    }
};

const char *systemName(const Target &target) {
    return target.os == Os::Freebsd ? "freebsd" : target.os == Os::Netbsd ? "netbsd" : "openbsd";
}

std::string versionName(const Version &version) {
    return std::to_string(version.major) + "." + std::to_string(version.minor);
}

bool olderVersion(const Version &left, const Version &right) {
    if (left.major != right.major)
        return left.major < right.major;
    if (left.minor != right.minor)
        return left.minor < right.minor;
    return left.patch < right.patch;
}

bool readAbilists(const std::string &libc, const Target &target, Abilists &abilists, std::string &error) {
    std::string path = libc + "/" + systemName(target) + "/abilists";
    auto buffer = llvm::MemoryBuffer::getFile(path);
    if (!buffer) {
        error = "unable to read " + path;
        return false;
    }
    abilists.contents = (*buffer)->getBuffer().str();
    Reader reader = {abilists.contents, 0, false};
    for (unsigned count = reader.byte(); count; count--)
        abilists.libraries.push_back(reader.text());
    for (unsigned count = reader.byte(); count; count--) {
        unsigned major = reader.byte();
        unsigned minor = reader.byte();
        unsigned patch = reader.byte();
        abilists.versions.push_back({major, minor, patch});
    }
    for (unsigned count = reader.byte(); count; count--)
        abilists.targets.push_back(reader.text());
    abilists.inclusions = reader.position;
    if (reader.failed || abilists.versions.empty()) {
        error = path + " is truncated";
        return false;
    }
    return true;
}

bool chooseVersion(const Abilists &abilists, const Target &target, size_t &index, bool &newer, std::string &error) {
    Version wanted = target.osVersion;
    if (target.os == Os::Freebsd)
        wanted = target.osVersion.major < 7 ? Version{0, 0, 0} : Version{1, target.osVersion.major - 7, 0};
    newer = false;
    for (index = 0; index < abilists.versions.size(); index++) {
        const Version &version = abilists.versions[index];
        if (olderVersion(version, wanted))
            continue;
        if (!olderVersion(wanted, version))
            return true;
        error = std::string(systemName(target)) + " " + versionName(target.osVersion) + " is not supported for " + target.name +
                "; the supported versions are";
        for (const Version &listed : abilists.versions)
            error += " " + versionName(listed);
        return false;
    }
    index = abilists.versions.size() - 1;
    newer = true;
    return true;
}

bool findTarget(const Abilists &abilists, const Target &target, size_t &index, std::string &error) {
    std::string name = abilistName(target);
    for (index = 0; index < abilists.targets.size(); index++) {
        if (abilists.targets[index] == name)
            return true;
    }
    error = std::string("the ") + systemName(target) + " C library is not available for " + name;
    return false;
}

enum class SymbolKind { Function, Object, ThreadLocal };

struct SymbolVersions {
    std::map<unsigned, std::pair<bool, uint64_t>> versioned;
    int unversioned = -1;
    bool unversionedWeak = false;
    uint64_t unversionedSize = 0;
};

void emitSymbol(std::string &assembly, const std::string &name, SymbolKind kind, const SymbolVersions &symbol,
                const std::vector<Version> &versions, const Target &target) {
    const std::string align = ".balign " + std::to_string(pointerBits(target) / 8) + "\n";
    const char *word = pointerBits(target) == 64 ? ".quad" : ".long";
    const char *type = kind == SymbolKind::Function ? "%function" : kind == SymbolKind::Object ? "%object" : "%tls_object";
    auto declare = [&](const std::string &local, bool weak, uint64_t size) {
        assembly += align + (weak ? ".weak " : ".globl ") + local + "\n.type " + local + ", " + type + "\n";
        if (kind != SymbolKind::Function)
            assembly += ".size " + local + ", " + std::to_string(size) + "\n";
    };

    if (symbol.unversioned >= 0) {
        declare(name, symbol.unversionedWeak, symbol.unversionedSize);
        assembly += name + ": " + word + " 0\n";
    }
    for (const auto &entry : symbol.versioned) {
        const Version &version = versions[entry.first];
        std::string local = name + "_FBSD_" + std::to_string(version.major) + "_" + std::to_string(version.minor);
        const char *at = entry.first == symbol.versioned.rbegin()->first ? "@@" : "@";
        declare(local, entry.second.first, entry.second.second);
        assembly += ".symver " + local + ", " + name + at + "FBSD_" + versionName(version);
        if (kind == SymbolKind::Function)
            assembly += std::string(", remove\n") + local + ": " + word + " 0\n";
        else
            assembly += "\n" + local + ": .fill " + std::to_string(entry.second.second) + ", 1, 0\n";
    }
}

bool emitSection(Reader &reader, std::string &assembly, SymbolKind kind, unsigned library, size_t targetIndex,
                 size_t versionIndex, const std::vector<Version> &versions, const Target &target) {
    unsigned count = reader.byte();
    count |= static_cast<unsigned>(reader.byte()) << 8;
    std::string name;
    SymbolVersions symbol;
    bool named = false;
    for (unsigned record = 0; record < count && !reader.failed; record++) {
        if (!named) {
            name = reader.text();
            symbol = SymbolVersions();
            named = true;
        }
        uint64_t targets = reader.leb128();
        uint64_t size = kind == SymbolKind::Function ? 0 : reader.leb128();
        uint8_t flags = reader.byte();
        bool unversioned = target.os != Os::Freebsd || (flags & (1 << 5));
        bool weak = flags & (1 << 6);
        bool terminal = flags & (1 << 7);
        bool included = (flags & 0x1f) == library && ((targets >> targetIndex) & 1);
        for (bool last = false; !last && !reader.failed;) {
            uint8_t part = reader.byte();
            last = part & 0x80;
            unsigned version = part & 0x7f;
            if (!included || version > versionIndex)
                continue;
            if (!unversioned) {
                symbol.versioned[version] = {weak, size};
            } else if (static_cast<int>(version) >= symbol.unversioned) {
                symbol.unversioned = static_cast<int>(version);
                symbol.unversionedWeak = weak;
                symbol.unversionedSize = size;
            }
        }
        if (terminal) {
            emitSymbol(assembly, name, kind, symbol, versions, target);
            named = false;
        }
    }
    return !reader.failed;
}

bool generateAssembly(const Abilists &abilists, unsigned library, size_t targetIndex, size_t versionIndex, const Target &target,
                      const std::string &libraryName, std::string &assembly) {
    Reader reader = {abilists.contents, abilists.inclusions, false};
    assembly = ".text\n";
    if (!emitSection(reader, assembly, SymbolKind::Function, library, targetIndex, versionIndex, abilists.versions, target))
        return false;
    assembly += ".data\n";
    // FreeBSD's libc.so.7 refers to these two, which its start files define, so a program must export them.
    if (target.os == Os::Freebsd && libraryName == "c") {
        const std::string word = pointerBits(target) == 64 ? ".quad" : ".long";
        assembly += ".balign " + std::to_string(pointerBits(target) / 8) + "\n.globl __progname\n.globl environ\n" + word +
                    " __progname\n" + word + " environ\n";
    }
    if (!emitSection(reader, assembly, SymbolKind::Object, library, targetIndex, versionIndex, abilists.versions, target))
        return false;
    if (target.os != Os::Freebsd)
        return true;
    assembly += ".tdata\n";
    return emitSection(reader, assembly, SymbolKind::ThreadLocal, library, targetIndex, versionIndex, abilists.versions, target);
}

std::string libraryFileName(const Target &target, const BsdLibrary &library) {
    std::string name = "lib" + std::string(library.name) + ".so";
    if (target.os != Os::Openbsd)
        name += "." + std::to_string(library.sover);
    return name;
}

}

std::vector<BsdLibrary> bsdLibraries(const Target &target) {
    const Version always = {0, 0, 0};
    std::vector<BsdLibrary> libraries;
    if (target.os == Os::Freebsd) {
        const unsigned util = target.osVersion.major >= 15 ? 10 : 9;
        libraries = {{"m", 5, always},    {"stdthreads", 0, always}, {"thr", 3, always}, {"c", 7, always},
                     {"dl", 1, always},   {"rt", 1, always},         {"ld", 1, always},  {"util", util, always},
                     {"execinfo", 1, always}, {"sys", 7, {15, 0, 0}}};
    } else if (target.os == Os::Netbsd) {
        libraries = {{"m", 0, always},  {"pthread", 1, always}, {"c", 12, always},       {"rt", 1, always},
                     {"ld", 0, always}, {"util", 7, always},    {"execinfo", 0, always}};
    } else if (target.os == Os::Openbsd) {
        libraries = {{"m", 0, always},  {"pthread", 0, always}, {"c", 0, always},
                     {"ld", 0, always}, {"util", 0, always},    {"execinfo", 0, always}};
    }
    return libraries;
}

std::string bsdSoname(const Target &target, const BsdLibrary &library) {
    if (std::string(library.name) == "ld")
        return dynamicLinkerFileName(target);
    return libraryFileName(target, library);
}

bool checkBsdVersion(const std::string &libc, const Target &target, std::string &error) {
    Abilists abilists;
    size_t targetIndex;
    size_t versionIndex;
    bool newer;
    return readAbilists(libc, target, abilists, error) && findTarget(abilists, target, targetIndex, error) &&
           chooseVersion(abilists, target, versionIndex, newer, error);
}

bool generateBsdStubs(PieceSession &session, const Target &target, const Sysroot &sysroot, const std::string &compiler,
                      std::vector<std::string> &libraries, std::string &error) {
    std::vector<BsdLibrary> present = bsdLibraries(target);
    std::vector<std::string> names;
    for (const BsdLibrary &library : present) {
        if (!olderVersion(target.osVersion, library.addedIn))
            names.push_back(libraryFileName(target, library));
    }
    if (session.dryRun) {
        libraries = names;
        return true;
    }

    Abilists abilists;
    size_t targetIndex;
    size_t versionIndex;
    bool newer;
    if (!readAbilists(sysroot.libc, target, abilists, error) || !findTarget(abilists, target, targetIndex, error) ||
        !chooseVersion(abilists, target, versionIndex, newer, error))
        return false;
    if (newer)
        llvm::errs() << "tonic: warning: there are no symbol lists for " << systemName(target) << " "
                     << versionName(target.osVersion) << "; using the newest\n";
    for (size_t index = 0; index < abilists.libraries.size(); index++) {
        if (index >= present.size() || abilists.libraries[index] != present[index].name) {
            error = std::string(systemName(target)) + " abilists lists an unexpected library " + abilists.libraries[index];
            return false;
        }
    }

    std::string versionMap;
    if (target.os == Os::Freebsd) {
        for (size_t index = 0; index <= versionIndex; index++)
            versionMap += "FBSD_" + versionName(abilists.versions[index]) + " { };\n";
    }
    const std::string abi = target.abi == Abi::None ? "" : std::string("-") + abiName(target.abi);
    const std::string compileName = std::string(archName(target.arch)) + "-" + systemName(target) + "." +
                                    versionName(target.osVersion) + abi;

    std::vector<CacheInput> inputs;
    inputs.push_back(CacheInput::string(pieceIdentity()));
    inputs.push_back(CacheInput::string("bsd-stubs"));
    inputs.push_back(CacheInput::string(compileName));
    inputs.push_back(CacheInput::fixedBytes(abilists.contents));

    if (!openPieceCache(session, sysroot, error)) {
        error = target.name + ": failed to build " + systemName(target) + " stubs: " + error;
        return false;
    }

    CacheEntry entry;
    std::string buildError;
    auto builder = [&](const std::string &workDirectory, CacheBuildResult &result, std::string &buildError) {
        std::string mapPath = workDirectory + "/all.map";
        if (target.os == Os::Freebsd && !writeFile(mapPath, versionMap, buildError))
            return false;

        for (unsigned index = 0; index < present.size(); index++) {
            const BsdLibrary &library = present[index];
            if (olderVersion(target.osVersion, library.addedIn))
                continue;
            std::string assembly;
            if (!generateAssembly(abilists, index, targetIndex, versionIndex, target, library.name, assembly)) {
                buildError = std::string(systemName(target)) + " abilists is truncated";
                return false;
            }
            std::string assemblyPath = workDirectory + "/" + library.name + ".s";
            std::string objectPath = workDirectory + "/" + library.name + ".o";
            if (!writeFile(assemblyPath, assembly, buildError))
                return false;
            if (!runPieceTool(compiler, {"cc", "-target", compileName, "-c", assemblyPath, "-o", objectPath}, objectPath,
                              buildError))
                return false;
            std::string fileName = libraryFileName(target, library);
            std::string sharedPath = workDirectory + "/" + fileName;
            std::vector<std::string> link = {"ld.lld", "-shared", "-soname", bsdSoname(target, library), "--build-id=none",
                                             "-o", sharedPath, objectPath};
            if (target.os == Os::Freebsd) {
                link.push_back("--version-script");
                link.push_back(mapPath);
            }
            if (!runPieceTool(compiler, link, sharedPath, buildError))
                return false;
            llvm::sys::fs::remove(assemblyPath);
            llvm::sys::fs::remove(objectPath);
            result.outputs.push_back(fileName);
        }
        if (target.os == Os::Freebsd)
            llvm::sys::fs::remove(mapPath);
        return true;
    };

    if (!session.cache.getOrBuild(inputs, builder, entry, buildError)) {
        error = target.name + ": failed to build " + systemName(target) + " stubs: " + buildError;
        return false;
    }
    entry.lock.release();

    for (const std::string &name : names)
        libraries.push_back(entry.path(name));
    return true;
}
