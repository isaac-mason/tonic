#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string_view>
#include <type_traits>

namespace rc {
namespace utils {

struct UncheckedSliceWriter {
    size_t pos = 0;
    uint8_t *slice = nullptr;
    size_t len = 0;

    void write(uint8_t byte);
    void writeSlice(std::string_view slice);
    std::string_view getWritten() const;
};

/// Emulates the Windows implementation of `iswdigit`, but only returns true
/// for the non-ASCII digits that `iswdigit` on Windows would return true for.
bool isNonAsciiDigit(uint32_t c);

enum class ErrorMessageType { err, warning, note };

// Minimal C++ stand-ins for the Zig standard library types the port uses.
struct Io {
    std::FILE *stderr_file = stderr;
};

struct Terminal {
    enum class Color {
        black,
        red,
        green,
        yellow,
        blue,
        magenta,
        cyan,
        white,
        bright_black,
        bright_red,
        bright_green,
        bright_yellow,
        bright_blue,
        bright_magenta,
        bright_cyan,
        bright_white,
        dim,
        bold,
        reset,
    };

    enum class Mode { no_color, escape_codes };

    std::FILE *writer = nullptr;
    Mode mode = Mode::no_color;

    enum class SetColorError { Ok, Canceled, Unexpected, WriteFailed };

    SetColorError setColor(Color color);
};

struct Reader {
    enum class Error { Ok, ReadFailed, EndOfStream };

    const uint8_t *buffer = nullptr;
    size_t seek = 0;
    size_t end = 0;

    static Reader fixed(std::string_view bytes);

    Error takeArray(size_t n, const uint8_t **out);
    Error takeByte(uint8_t &out);
    Error discardAll(size_t n);
    Error readSliceAll(uint8_t *out, size_t len);

    template <typename T>
    Error takeInt(T &out) {
        uint8_t bytes[sizeof(T)];
        Error err = readSliceAll(bytes, sizeof(T));
        if (err != Error::Ok) return err;
        std::memcpy(&out, bytes, sizeof(T));
        if (!hostLittleEndian()) {
            uint8_t *p = reinterpret_cast<uint8_t *>(&out);
            for (size_t i = 0; i < sizeof(T) / 2; i++) {
                uint8_t swap = p[i];
                p[i] = p[sizeof(T) - 1 - i];
                p[sizeof(T) - 1 - i] = swap;
            }
        }
        return Error::Ok;
    }

    template <typename T>
    Error takeStruct(T &out) {
        uint8_t bytes[sizeof(T)];
        Error err = readSliceAll(bytes, sizeof(T));
        if (err != Error::Ok) return err;
        std::memcpy(&out, bytes, sizeof(T));
        return Error::Ok;
    }

    static bool hostLittleEndian();
};

struct Writer {
    enum class Error { Ok, WriteFailed };

    uint8_t *buffer = nullptr;
    size_t capacity = 0;
    size_t pos = 0;

    static Writer fixed(uint8_t *buffer, size_t len);

    Error writeAll(std::string_view bytes);

    template <typename T>
    Error writeInt(T value) {
        uint8_t bytes[sizeof(T)];
        std::memcpy(bytes, &value, sizeof(T));
        if (!Reader::hostLittleEndian()) {
            for (size_t i = 0; i < sizeof(T) / 2; i++) {
                uint8_t swap = bytes[i];
                bytes[i] = bytes[sizeof(T) - 1 - i];
                bytes[sizeof(T) - 1 - i] = swap;
            }
        }
        return writeAll(std::string_view(reinterpret_cast<const char *>(bytes), sizeof(T)));
    }
};

enum class RenderErrorMessageError { Ok, Canceled, Unexpected, WriteFailed };

RenderErrorMessageError renderErrorMessageToStderr(Io io, ErrorMessageType msg_type, const char *format, ...);

/// Used for generic colored errors/warnings/notes, more context-specific error messages
/// are handled elsewhere.
RenderErrorMessageError renderErrorMessage(Terminal t, ErrorMessageType msg_type, const char *format, ...);

bool isLineEndingPair(uint8_t first, uint8_t second);

// Helpers for Zig standard library calls with no direct C++ equivalent.

/// Reproduces std.fmt.charToDigit.
std::optional<uint8_t> charToDigit(char c, uint8_t radix);

/// Reproduces std.ascii.toLower.
char asciiToLower(char c);

/// Reproduces std.ascii.isAlphabetic.
bool asciiIsAlphabetic(char c);

/// Reproduces std.ascii.isAlphanumeric.
bool asciiIsAlphanumeric(char c);

/// Reproduces std.ascii.isDigit.
bool asciiIsDigit(char c);

/// Reproduces std.ascii.eqlIgnoreCase.
bool asciiEqlIgnoreCase(std::string_view a, std::string_view b);

/// Reproduces std.mem.splitAny over bytes.
struct SplitAny {
    std::string_view buffer;
    std::string_view delimiters;
    std::optional<size_t> index = 0;

    std::string_view first();
    std::optional<std::string_view> next();
};

/// Reproduces std.mem.splitAny.
SplitAny splitAny(std::string_view buffer, std::string_view delimiters);

/// Reproduces std.ascii.isWhitespace.
bool asciiIsWhitespace(uint8_t c);

/// Reproduces std.ascii.endsWithIgnoreCase.
bool asciiEndsWithIgnoreCase(std::string_view str, std::string_view suffix);

/// Reproduces std.mem.tokenizeAny over bytes.
struct TokenizeAny {
    std::string_view buffer;
    std::string_view delimiters;
    size_t index = 0;

    std::optional<std::string_view> next();
    std::string_view rest() const;
};

/// Reproduces std.mem.tokenizeAny.
TokenizeAny tokenizeAny(std::string_view buffer, std::string_view delimiters);

/// Reproduces std.fmt.parseUnsigned for usize.
bool parseUnsigned(std::string_view buf, uint8_t base, size_t &out);

/// Reproduces std.unicode.utf8Encode.
std::optional<uint8_t> utf8Encode(uint32_t c, uint8_t out[4]);

/// Reproduces std.mem.readInt for a little-endian integer.
template <typename T>
T readIntLittle(const uint8_t *bytes) {
    T value;
    uint8_t copy[sizeof(T)];
    std::memcpy(copy, bytes, sizeof(T));
    if (!Reader::hostLittleEndian()) {
        for (size_t i = 0; i < sizeof(T) / 2; i++) {
            uint8_t swap = copy[i];
            copy[i] = copy[sizeof(T) - 1 - i];
            copy[sizeof(T) - 1 - i] = swap;
        }
    }
    std::memcpy(&value, copy, sizeof(T));
    return value;
}

/// Reproduces std.mem.readInt for a native-endian integer.
template <typename T>
T readIntNative(const uint8_t *bytes) {
    T value;
    std::memcpy(&value, bytes, sizeof(T));
    return value;
}

/// Reproduces std.mem.writeInt for a little-endian integer.
template <typename T>
void writeIntLittle(uint8_t *bytes, T value) {
    uint8_t copy[sizeof(T)];
    std::memcpy(copy, &value, sizeof(T));
    if (!Reader::hostLittleEndian()) {
        for (size_t i = 0; i < sizeof(T) / 2; i++) {
            uint8_t swap = copy[i];
            copy[i] = copy[sizeof(T) - 1 - i];
            copy[sizeof(T) - 1 - i] = swap;
        }
    }
    std::memcpy(bytes, copy, sizeof(T));
}

/// Reproduces std.mem.littleToNative.
template <typename T>
T littleToNative(T value) {
    if (Reader::hostLittleEndian()) return value;
    uint8_t *p = reinterpret_cast<uint8_t *>(&value);
    for (size_t i = 0; i < sizeof(T) / 2; i++) {
        uint8_t swap = p[i];
        p[i] = p[sizeof(T) - 1 - i];
        p[sizeof(T) - 1 - i] = swap;
    }
    return value;
}

} // namespace utils
} // namespace rc
