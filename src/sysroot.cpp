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

std::string libraryDirectory(const std::string &executable) {
    return join(llvm::sys::path::parent_path(executable).str(), "lib");
}

Sysroot locateSysroot(const std::string &executable, const Target &target) {
    Sysroot sysroot;
    sysroot.library = libraryDirectory(executable);
    sysroot.builtinHeaders = join(sysroot.library, "include");
    sysroot.libc = join(sysroot.library, "libc");
    sysroot.cxxHeaders = join(join(sysroot.library, "libcxx"), "include");
    sysroot.cxxabiHeaders = join(join(sysroot.library, "libcxxabi"), "include");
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
        directories.push_back(join(join(join(sysroot.libc, "darwin"), "usr"), "include"));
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
        defines.push_back("-D_WIN32_WINNT=0x" + hex4(target.windowsVersion));
        defines.push_back("-D__CRT__NO_INLINE");
    }
    return defines;
}

std::vector<std::string> cxxDefines(const Target &target) {
    std::vector<std::string> defines = {
        "-D_LIBCPP_ABI_VERSION=1",
        "-D_LIBCPP_ABI_NAMESPACE=__1",
        "-D_LIBCPP_HAS_THREADS=1",
        "-D_LIBCPP_HAS_MONOTONIC_CLOCK",
        "-D_LIBCPP_HAS_TERMINAL",
        target.libc == Libc::Musl ? "-D_LIBCPP_HAS_MUSL_LIBC=1" : "-D_LIBCPP_HAS_MUSL_LIBC=0",
        "-D_LIBCPP_HAS_VENDOR_AVAILABILITY_ANNOTATIONS=0",
        "-D_LIBCPP_HAS_FILESYSTEM",
        "-D_LIBCPP_HAS_RANDOM_DEVICE",
        "-D_LIBCPP_HAS_LOCALIZATION",
        "-D_LIBCPP_HAS_UNICODE",
        "-D_LIBCPP_HAS_WIDE_CHARACTERS",
        "-D_LIBCPP_HAS_NO_STD_MODULES",
    };
    if (target.os == Os::Linux) {
        defines.push_back("-D_LIBCPP_HAS_TIME_ZONE_DATABASE");
    }
    defines.push_back("-D_LIBCPP_PSTL_BACKEND_SERIAL");
    defines.push_back("-D_LIBCPP_HARDENING_MODE_DEFAULT=_LIBCPP_HARDENING_MODE_NONE");
    defines.push_back("-D_LIBCPP_ASSERTION_SEMANTIC_DEFAULT=_LIBCPP_ASSERTION_SEMANTIC_HARDENING_DEPENDENT");
    return defines;
}
