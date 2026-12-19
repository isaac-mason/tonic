#include "sysroot.h"

#include "llvm/Support/Path.h"

#include <stdio.h>

namespace {

std::string join(const std::string &directory, const std::string &name) {
    return directory + "/" + name;
}

std::string hex4(unsigned value) {
    char text[16];
    snprintf(text, sizeof text, "%04x", value);
    return text;
}

}

std::string glibcVariant(const Version &version) {
    if (version.major == 2 && version.minor <= 32) {
        return "glibc-2.32";
    }
    if (version.major == 2 && version.minor == 33) {
        return "glibc-2.33";
    }
    return "glibc-2.34";
}

std::string dynamicLinkerFileName(const Target &target) {
    return target.arch == Arch::X86_64 ? "ld-linux-x86-64.so.2" : "ld-linux-aarch64.so.1";
}

Sysroot locateSysroot(const std::string &executable, const Target &target) {
    Sysroot sysroot;
    sysroot.library = std::string(llvm::sys::path::parent_path(llvm::sys::path::parent_path(executable))) + "/lib";
    sysroot.builtinHeaders = join(sysroot.library, "include");
    sysroot.libc = join(sysroot.library, "libc");
    sysroot.pieces = join(sysroot.library, target.name);
    return sysroot;
}

std::vector<std::string> libcIncludeDirectories(const Sysroot &sysroot, const Target &target) {
    std::string include = join(sysroot.libc, "include");
    std::vector<std::string> directories;
    switch (target.libc) {
    case Libc::None:
        break;
    case Libc::Darwin:
        directories.push_back(join(include, "any-darwin-any"));
        break;
    case Libc::Musl:
        directories.push_back(join(include, std::string(archName(target.arch)) + "-linux-musl"));
        directories.push_back(join(include, "generic-musl"));
        directories.push_back(join(include, std::string(target.arch == Arch::X86_64 ? "x86" : archName(target.arch)) + "-linux-any"));
        directories.push_back(join(include, "any-linux-any"));
        break;
    case Libc::Glibc:
        directories.push_back(join(include, std::string(target.arch == Arch::X86_64 ? "x86" : archName(target.arch)) + "-linux-gnu"));
        directories.push_back(join(include, "generic-glibc"));
        directories.push_back(join(include, std::string(target.arch == Arch::X86_64 ? "x86" : archName(target.arch)) + "-linux-any"));
        directories.push_back(join(include, "any-linux-any"));
        break;
    case Libc::Mingw:
        directories.push_back(join(include, std::string(archName(target.arch)) + "-windows-gnu"));
        directories.push_back(join(include, "generic-mingw"));
        directories.push_back(join(include, std::string(archName(target.arch)) + "-windows-any"));
        directories.push_back(join(include, "any-windows-any"));
        break;
    }
    return directories;
}

std::vector<std::string> libcDefines(const Target &target) {
    std::vector<std::string> defines;
    if (target.libc == Libc::Glibc) {
        defines.push_back("-D__GLIBC_MINOR__=" + std::to_string(target.glibc.minor));
    } else if (target.libc == Libc::Mingw) {
        defines.push_back("-D__MSVCRT_VERSION__=0xE00");
        defines.push_back("-D_WIN32_WINNT=0x" + hex4(0x0A00));
        defines.push_back("-D__CRT__NO_INLINE");
    }
    return defines;
}
