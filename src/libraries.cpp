#include "libraries.h"

#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/BinaryFormat/Magic.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"

namespace {

const unsigned maximumScriptDepth = 8;

bool contains(llvm::ArrayRef<const char *> names, llvm::StringRef name, bool ignoreCase) {
    return llvm::any_of(names, [&](const char *candidate) {
        return ignoreCase ? name.equals_insensitive(candidate) : name == candidate;
    });
}

bool isLibcName(const Target &target, llvm::StringRef name, bool ignoreCase) {
    if (contains({"c"}, name, ignoreCase)) {
        return true;
    }
    switch (target.libc) {
    case Libc::None:
        return false;
    case Libc::Mingw:
        return contains({"adsiid", "amstrmid", "bits", "delayimp", "dloadhelper", "dmoguids", "dxerr8", "dxerr9", "dxguid", "ksguid", "largeint", "m", "mfuuid", "mingw32", "mingwex", "mingwthrd", "moldname", "msvcrt", "msvcrt-os", "portabledeviceguids", "pthread", ":libpthread.a", "strmiids", "uuid", "wbemuuid", "wiaguid", "winpthread", "wmcodecdspuuid"}, name, ignoreCase);
    case Libc::Bionic:
        return contains({"m", "dl", "rt", "pthread"}, name, ignoreCase);
    case Libc::Musl:
        return contains({"m", "rt", "pthread", "util", "resolv", "dl", "crypt", "xnet"}, name, ignoreCase);
    case Libc::Glibc:
        return contains({"m", "rt", "pthread", "util", "resolv", "dl"}, name, ignoreCase);
    case Libc::Freebsd:
        return contains({"dl", "execinfo", "m", "pthread", "rt", "stdthreads", "thr", "util", "xnet"}, name, ignoreCase);
    case Libc::Netbsd:
        return contains({"execinfo", "m", "pthread", "rt", "util"}, name, ignoreCase);
    case Libc::Openbsd:
        return contains({"execinfo", "m", "pthread", "util"}, name, ignoreCase);
    case Libc::Darwin:
        return contains({"System", "dbm", "dl", "info", "m", "poll", "proc", "pthread", "rpcsvc", "mx"}, name, ignoreCase);
    }
    return false;
}

struct Candidate {
    std::string file;
    LibraryKind kind;
};

std::vector<Candidate> candidates(const Target &target, llvm::StringRef name, bool staticOnly) {
    std::string text = name.str();
    std::vector<Candidate> files;
    if (name.consume_front(":")) {
        return {{name.str(), LibraryKind::Static}};
    }
    switch (target.flavor) {
    case LinkerFlavor::Elf:
        files = {{"lib" + text + ".so", LibraryKind::Shared}, {"lib" + text + ".a", LibraryKind::Static}};
        break;
    case LinkerFlavor::MachO:
        files = {{"lib" + text + ".tbd", LibraryKind::Shared}, {"lib" + text + ".dylib", LibraryKind::Shared}, {"lib" + text + ".so", LibraryKind::Shared}, {"lib" + text + ".a", LibraryKind::Static}};
        break;
    case LinkerFlavor::Coff:
        files = {{"lib" + text + ".dll.a", LibraryKind::Shared}, {text + ".dll.a", LibraryKind::Shared}, {"lib" + text + ".a", LibraryKind::Static}, {text + ".lib", LibraryKind::Static}, {"lib" + text + ".dll", LibraryKind::Shared}, {text + ".dll", LibraryKind::Shared}};
        break;
    case LinkerFlavor::Wasm:
        files = {{"lib" + text + ".a", LibraryKind::Static}};
        break;
    }
    if (staticOnly) {
        llvm::erase_if(files, [](const Candidate &candidate) { return candidate.kind == LibraryKind::Shared; });
    }
    return files;
}

std::string locate(const Target &target, llvm::StringRef name, const std::vector<std::string> &directories, bool staticOnly, LibraryKind &kind) {
    std::vector<Candidate> files = candidates(target, name, staticOnly);
    for (const std::string &directory : directories) {
        for (const Candidate &candidate : files) {
            llvm::SmallString<256> path(directory);
            llvm::sys::path::append(path, candidate.file);
            if (llvm::sys::fs::exists(path) && !llvm::sys::fs::is_directory(path)) {
                kind = candidate.kind;
                return std::string(path);
            }
        }
    }
    kind = LibraryKind::Missing;
    return "";
}

bool isShared(const Target &target, const std::string &path, const std::vector<std::string> &directories, unsigned depth) {
    llvm::file_magic magic;
    if (llvm::identify_magic(path, magic)) {
        return false;
    }
    if (magic == llvm::file_magic::elf_shared_object) {
        return true;
    }
    if (magic != llvm::file_magic::unknown || depth == maximumScriptDepth) {
        return false;
    }
    llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> script = llvm::MemoryBuffer::getFile(path);
    if (!script) {
        return false;
    }
    llvm::SmallVector<llvm::StringRef, 16> tokens;
    llvm::SplitString((*script)->getBuffer(), tokens, " \t\r\n(),;\"");
    for (llvm::StringRef token : tokens) {
        std::string input;
        if (token.consume_front("-l")) {
            LibraryKind kind;
            input = locate(target, token, directories, false, kind);
        } else if (token.contains(".so") || token.ends_with(".a")) {
            input = token.str();
            if (!llvm::sys::fs::exists(input)) {
                LibraryKind kind;
                input = locate(target, (":" + token).str(), directories, false, kind);
            }
        }
        if (!input.empty() && isShared(target, input, directories, depth + 1)) {
            return true;
        }
    }
    return false;
}

}

std::string sharedCxxFile(const Target &target) {
    return target.isWindows ? "libc++.dll" : target.isDarwin ? "libc++_shared.dylib" : "libc++_shared.so";
}

std::string sharedCxxLinkFile(const Target &target) {
    return sharedCxxFile(target) + (target.isWindows ? ".a" : "");
}

std::string sharedUnwinderFile(const Target &target) {
    return target.libc == Libc::Mingw ? "libunwind.dll" : target.libc == Libc::Musl || isBsd(target) ? "libunwind.so.1" : "";
}

std::string sharedUnwinderLinkFile(const Target &target) {
    return sharedUnwinderFile(target) + (target.isWindows ? ".a" : "");
}

LibraryRole libraryRole(const Target &target, llvm::StringRef name) {
    bool ignoreCase = target.isDarwin || target.isWindows;
    if (isLibcName(target, name, ignoreCase)) {
        return LibraryRole::Libc;
    }
    if (contains({"c++", "stdc++", "c++abi", "supc++"}, name, ignoreCase)) {
        return LibraryRole::Cxx;
    }
    if (name == "gcc_s") {
        return LibraryRole::CompilerRuntimeAndUnwinder;
    }
    if (contains({"compiler_rt", "gcc", "atomic", "ssp"}, name, false)) {
        return LibraryRole::CompilerRuntime;
    }
    if (contains({"unwind", "gcc_eh"}, name, false)) {
        return LibraryRole::Unwinder;
    }
    return LibraryRole::None;
}

LibraryKind findLibrary(const Target &target, llvm::StringRef name, const std::vector<std::string> &directories, bool staticOnly) {
    LibraryKind kind;
    std::string path = locate(target, name, directories, staticOnly, kind);
    if (kind != LibraryKind::Missing && target.flavor == LinkerFlavor::Elf) {
        return isShared(target, path, directories, 0) ? LibraryKind::Shared : LibraryKind::Static;
    }
    return kind;
}

bool isSharedLibrary(const Target &target, const std::string &path, const std::vector<std::string> &directories) {
    return target.flavor == LinkerFlavor::Elf && isShared(target, path, directories, 0);
}
