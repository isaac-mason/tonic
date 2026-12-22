#include "target.h"

#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringRef.h"
#include "llvm/Object/ELFObjectFile.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/VersionTuple.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/TargetParser/Triple.h"

#include <algorithm>
#include <memory>
#include <vector>

namespace {

const unsigned maximumInterpreterDepth = 8;

std::string programInterpreter(std::string path) {
    for (unsigned depth = 0; depth < maximumInterpreterDepth; depth++) {
        llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> buffer = llvm::MemoryBuffer::getFile(path, false, false);
        if (!buffer) {
            return "";
        }
        llvm::StringRef contents = (*buffer)->getBuffer();
        if (contents.consume_front("#!")) {
            path = contents.take_until([](char c) { return c == '\n'; }).ltrim(" \t").take_until([](char c) { return c == ' ' || c == '\t' || c == '\0'; }).str();
            continue;
        }
        llvm::Expected<llvm::object::ELFFile<llvm::object::ELF64LE>> file = llvm::object::ELFFile<llvm::object::ELF64LE>::create(contents);
        if (!file) {
            llvm::consumeError(file.takeError());
            return "";
        }
        auto headers = file->program_headers();
        if (!headers) {
            llvm::consumeError(headers.takeError());
            return "";
        }
        for (const auto &header : *headers) {
            if (header.p_type == llvm::ELF::PT_INTERP && header.p_offset <= contents.size()) {
                return contents.substr(header.p_offset, header.p_filesz).take_until([](char c) { return c == '\0'; }).str();
            }
        }
        return "";
    }
    return "";
}

std::string glibcVersionSuffix(llvm::StringRef arch, llvm::StringRef interpreter) {
    std::string triple = arch.str() + "-linux-gnu";
    std::vector<std::string> directories = {llvm::sys::path::parent_path(interpreter).str(), "/lib/" + triple, "/usr/lib/" + triple, "/lib64", "/usr/lib64", "/lib", "/usr/lib"};
    llvm::SmallString<256> resolved;
    if (!llvm::sys::fs::real_path(interpreter, resolved)) {
        directories.insert(directories.begin(), llvm::sys::path::parent_path(resolved).str());
    }
    for (const std::string &directory : directories) {
        llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> library = llvm::MemoryBuffer::getFile(directory + "/libc.so.6", false, false);
        if (!library) {
            continue;
        }
        const llvm::StringRef prefix("GLIBC_2.");
        unsigned newest = 0;
        llvm::StringRef contents = (*library)->getBuffer();
        for (size_t at = contents.find(prefix); at != llvm::StringRef::npos; at = contents.find(prefix, at + prefix.size())) {
            unsigned minor = 0;
            llvm::StringRef number = contents.substr(at + prefix.size()).take_while([](char c) { return c >= '0' && c <= '9'; });
            if (!number.getAsInteger(10, minor)) {
                newest = std::max(newest, minor);
            }
        }
        if (newest != 0) {
            return ".2." + std::to_string(newest);
        }
    }
    return "";
}

}

std::string hostTargetName() {
    llvm::Triple triple(llvm::sys::getProcessTriple());
    std::string arch = triple.isAArch64() ? "aarch64" : triple.getArchName().str();
    if (triple.isOSDarwin()) {
        llvm::VersionTuple version;
        return arch + "-macos" + (triple.getMacOSXVersion(version) ? "." + std::to_string(version.getMajor()) + "." + std::to_string(version.getMinor().value_or(0)) : "");
    }
    if (triple.isOSWindows()) {
        return arch + "-windows-gnu";
    }
    std::string interpreter = programInterpreter("/usr/bin/env");
    if (!llvm::sys::path::filename(interpreter).starts_with("ld-linux")) {
        return arch + "-linux-musl";
    }
    return arch + "-linux-gnu" + glibcVersionSuffix(arch, interpreter);
}
