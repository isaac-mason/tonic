#include "rc/files.h"

#include <cerrno>
#include <cstdlib>
#include <sys/stat.h>

#ifdef _WIN32
#include <windows.h>
#endif

namespace rc {
namespace files {

#ifdef _WIN32

namespace {

bool widen(const char *text, std::wstring &wide) {
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, nullptr, 0);
    if (length == 0) {
        errno = EILSEQ;
        return false;
    }
    wide.resize(length);
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, -1, &wide[0], length);
    return true;
}

}

std::FILE *open(const char *path, const char *mode) {
    std::wstring widePath;
    std::wstring wideMode;
    return widen(path, widePath) && widen(mode, wideMode) ? _wfopen(widePath.c_str(), wideMode.c_str()) : nullptr;
}

int remove(const char *path) {
    std::wstring wide;
    return widen(path, wide) ? _wremove(wide.c_str()) : -1;
}

int status(const char *path, bool &directory) {
    std::wstring wide;
    struct stat status;
    if (!widen(path, wide) || wstat(wide.c_str(), &status) != 0) {
        return errno;
    }
    directory = S_ISDIR(status.st_mode);
    return 0;
}

std::optional<std::string> variable(const char *name) {
    std::wstring wide;
    const wchar_t *value = widen(name, wide) ? _wgetenv(wide.c_str()) : nullptr;
    if (value == nullptr) {
        return std::nullopt;
    }
    std::string narrow(WideCharToMultiByte(CP_UTF8, 0, value, -1, nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, value, -1, &narrow[0], narrow.size(), nullptr, nullptr);
    narrow.pop_back();
    return narrow;
}

#else

std::FILE *open(const char *path, const char *mode) {
    return std::fopen(path, mode);
}

int remove(const char *path) {
    return std::remove(path);
}

int status(const char *path, bool &directory) {
    struct stat status;
    if (stat(path, &status) != 0) {
        return errno;
    }
    directory = S_ISDIR(status.st_mode);
    return 0;
}

std::optional<std::string> variable(const char *name) {
    const char *value = std::getenv(name);
    return value ? std::optional<std::string>(value) : std::nullopt;
}

#endif

}
}
