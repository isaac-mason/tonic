#pragma once

#include "llvm/ADT/StringRef.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/Path.h"
#include "llvm/Support/raw_ostream.h"

#include "target.h"

#include <string>
#include <system_error>
#include <vector>

inline bool endsWith(llvm::StringRef text, llvm::StringRef suffix) {
    return text.ends_with(suffix);
}

inline bool startsWith(llvm::StringRef text, llvm::StringRef prefix) {
    return text.starts_with(prefix);
}

inline std::string fileNameOf(const std::string &path) {
    return llvm::sys::path::filename(path).str();
}

inline bool writeFile(const std::string &path, llvm::StringRef contents, std::string &error, llvm::sys::fs::OpenFlags flags = llvm::sys::fs::OF_None) {
    std::error_code ec;
    llvm::raw_fd_ostream stream(path, ec, flags);
    if (!ec) {
        stream << contents;
        stream.close();
        ec = stream.error();
        stream.clear_error();
    }
    if (ec) {
        error = "unable to write " + path + ": " + ec.message();
        return false;
    }
    return true;
}

inline bool canWrite(const std::string &path, std::string &error) {
    bool written = writeFile(path, std::string(1 << 20, 'x'), error);
    llvm::sys::fs::remove(path);
    return written;
}

inline bool readDirectory(const std::string &path, std::vector<std::string> &names, std::string &error) {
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

inline bool readSourceList(const std::string &path, std::vector<std::string> &names, std::string &error) {
    auto buffer = llvm::MemoryBuffer::getFile(path);
    if (!buffer) {
        error = "read source list '" + path + "': " + buffer.getError().message();
        return false;
    }
    size_t count = names.size();
    for (llvm::StringRef text = buffer->get()->getBuffer(); !text.empty();) {
        auto [line, rest] = text.split('\n');
        if (!line.trim().empty()) names.push_back(line.trim().str());
        text = rest;
    }
    if (names.size() == count) {
        error = "source list '" + path + "' is empty";
        return false;
    }
    return true;
}

inline std::vector<std::string> commonFlags(const Target &target, bool pic, bool functionSections = true) {
    std::vector<std::string> flags;
    flags.push_back(pic ? "-fPIE" : "-fno-PIE");
    flags.push_back(pic ? "-fPIC" : "-fno-PIC");
    flags.push_back("-O2");
    if (target.arch == Arch::X86_64)
        flags.push_back("-mred-zone");
    flags.push_back("-fomit-frame-pointer");
    flags.push_back("-fno-stack-protector");
    flags.push_back(functionSections ? "-ffunction-sections" : "-fno-function-sections");
    flags.push_back("-fdata-sections");
    flags.push_back("-fasynchronous-unwind-tables");
    flags.push_back("-ffile-prefix-map=@root@=.");
    return flags;
}
