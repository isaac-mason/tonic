#include "rc/utils.h"

#include <cstdarg>
#include <cstring>
#include <limits>

#ifdef _WIN32
#include <io.h>
#define RC_ISATTY _isatty
#define RC_FILENO _fileno
#else
#include <unistd.h>
#define RC_ISATTY isatty
#define RC_FILENO fileno
#endif

namespace rc {
namespace utils {

void UncheckedSliceWriter::write(uint8_t byte) {
    slice[pos] = byte;
    pos += 1;
}

void UncheckedSliceWriter::writeSlice(std::string_view slice_) {
    for (char c : slice_) {
        write(static_cast<uint8_t>(c));
    }
}

std::string_view UncheckedSliceWriter::getWritten() const {
    return std::string_view(reinterpret_cast<const char *>(slice), pos);
}

bool isNonAsciiDigit(uint32_t c) {
    if (c == 0xB2 || c == 0xB3 || c == 0xB9) return true;
    return (c >= 0x660 && c <= 0x669) ||
           (c >= 0x6F0 && c <= 0x6F9) ||
           (c >= 0x7C0 && c <= 0x7C9) ||
           (c >= 0x966 && c <= 0x96F) ||
           (c >= 0x9E6 && c <= 0x9EF) ||
           (c >= 0xA66 && c <= 0xA6F) ||
           (c >= 0xAE6 && c <= 0xAEF) ||
           (c >= 0xB66 && c <= 0xB6F) ||
           (c >= 0xBE6 && c <= 0xBEF) ||
           (c >= 0xC66 && c <= 0xC6F) ||
           (c >= 0xCE6 && c <= 0xCEF) ||
           (c >= 0xD66 && c <= 0xD6F) ||
           (c >= 0xE50 && c <= 0xE59) ||
           (c >= 0xED0 && c <= 0xED9) ||
           (c >= 0xF20 && c <= 0xF29) ||
           (c >= 0x1040 && c <= 0x1049) ||
           (c >= 0x1090 && c <= 0x1099) ||
           (c >= 0x17E0 && c <= 0x17E9) ||
           (c >= 0x1810 && c <= 0x1819) ||
           (c >= 0x1946 && c <= 0x194F) ||
           (c >= 0x19D0 && c <= 0x19D9) ||
           (c >= 0x1B50 && c <= 0x1B59) ||
           (c >= 0x1BB0 && c <= 0x1BB9) ||
           (c >= 0x1C40 && c <= 0x1C49) ||
           (c >= 0x1C50 && c <= 0x1C59) ||
           (c >= 0xA620 && c <= 0xA629) ||
           (c >= 0xA8D0 && c <= 0xA8D9) ||
           (c >= 0xA900 && c <= 0xA909) ||
           (c >= 0xAA50 && c <= 0xAA59) ||
           (c >= 0xFF10 && c <= 0xFF19);
}

Terminal::SetColorError Terminal::setColor(Color color) {
    if (mode == Mode::no_color) return SetColorError::Ok;
    const char *color_string = nullptr;
    switch (color) {
    case Color::black: color_string = "\x1b[30m"; break;
    case Color::red: color_string = "\x1b[31m"; break;
    case Color::green: color_string = "\x1b[32m"; break;
    case Color::yellow: color_string = "\x1b[33m"; break;
    case Color::blue: color_string = "\x1b[34m"; break;
    case Color::magenta: color_string = "\x1b[35m"; break;
    case Color::cyan: color_string = "\x1b[36m"; break;
    case Color::white: color_string = "\x1b[37m"; break;
    case Color::bright_black: color_string = "\x1b[90m"; break;
    case Color::bright_red: color_string = "\x1b[91m"; break;
    case Color::bright_green: color_string = "\x1b[92m"; break;
    case Color::bright_yellow: color_string = "\x1b[93m"; break;
    case Color::bright_blue: color_string = "\x1b[94m"; break;
    case Color::bright_magenta: color_string = "\x1b[95m"; break;
    case Color::bright_cyan: color_string = "\x1b[96m"; break;
    case Color::bright_white: color_string = "\x1b[97m"; break;
    case Color::bold: color_string = "\x1b[1m"; break;
    case Color::dim: color_string = "\x1b[2m"; break;
    case Color::reset: color_string = "\x1b[0m"; break;
    }
    if (std::fwrite(color_string, 1, std::strlen(color_string), writer) != std::strlen(color_string)) {
        return SetColorError::WriteFailed;
    }
    return SetColorError::Ok;
}

namespace {

RenderErrorMessageError mapColorError(Terminal::SetColorError err) {
    switch (err) {
    case Terminal::SetColorError::Ok: return RenderErrorMessageError::Ok;
    case Terminal::SetColorError::Canceled: return RenderErrorMessageError::Canceled;
    case Terminal::SetColorError::Unexpected: return RenderErrorMessageError::Unexpected;
    case Terminal::SetColorError::WriteFailed: return RenderErrorMessageError::WriteFailed;
    }
    return RenderErrorMessageError::Unexpected;
}

RenderErrorMessageError writeAll(Terminal &t, const char *text) {
    size_t len = std::strlen(text);
    if (std::fwrite(text, 1, len, t.writer) != len) return RenderErrorMessageError::WriteFailed;
    return RenderErrorMessageError::Ok;
}

RenderErrorMessageError renderErrorMessageV(Terminal t, ErrorMessageType msg_type, const char *format, va_list args) {
    RenderErrorMessageError err = RenderErrorMessageError::Ok;
    switch (msg_type) {
    case ErrorMessageType::err:
        err = mapColorError(t.setColor(Terminal::Color::bold));
        if (err != RenderErrorMessageError::Ok) return err;
        err = mapColorError(t.setColor(Terminal::Color::red));
        if (err != RenderErrorMessageError::Ok) return err;
        err = writeAll(t, "error: ");
        if (err != RenderErrorMessageError::Ok) return err;
        break;
    case ErrorMessageType::warning:
        err = mapColorError(t.setColor(Terminal::Color::bold));
        if (err != RenderErrorMessageError::Ok) return err;
        err = mapColorError(t.setColor(Terminal::Color::yellow));
        if (err != RenderErrorMessageError::Ok) return err;
        err = writeAll(t, "warning: ");
        if (err != RenderErrorMessageError::Ok) return err;
        break;
    case ErrorMessageType::note:
        err = mapColorError(t.setColor(Terminal::Color::reset));
        if (err != RenderErrorMessageError::Ok) return err;
        err = mapColorError(t.setColor(Terminal::Color::cyan));
        if (err != RenderErrorMessageError::Ok) return err;
        err = writeAll(t, "note: ");
        if (err != RenderErrorMessageError::Ok) return err;
        break;
    }
    err = mapColorError(t.setColor(Terminal::Color::reset));
    if (err != RenderErrorMessageError::Ok) return err;
    if (msg_type == ErrorMessageType::err) {
        err = mapColorError(t.setColor(Terminal::Color::bold));
        if (err != RenderErrorMessageError::Ok) return err;
    }
    if (std::vfprintf(t.writer, format, args) < 0) return RenderErrorMessageError::WriteFailed;
    if (std::fwrite("\n", 1, 1, t.writer) != 1) return RenderErrorMessageError::WriteFailed;
    err = mapColorError(t.setColor(Terminal::Color::reset));
    if (err != RenderErrorMessageError::Ok) return err;
    return RenderErrorMessageError::Ok;
}

} // namespace

RenderErrorMessageError renderErrorMessageToStderr(Io io, ErrorMessageType msg_type, const char *format, ...) {
    Terminal t;
    t.writer = io.stderr_file;
    t.mode = RC_ISATTY(RC_FILENO(io.stderr_file)) ? Terminal::Mode::escape_codes : Terminal::Mode::no_color;
    va_list args;
    va_start(args, format);
    RenderErrorMessageError err = renderErrorMessageV(t, msg_type, format, args);
    va_end(args);
    return err;
}

RenderErrorMessageError renderErrorMessage(Terminal t, ErrorMessageType msg_type, const char *format, ...) {
    va_list args;
    va_start(args, format);
    RenderErrorMessageError err = renderErrorMessageV(t, msg_type, format, args);
    va_end(args);
    return err;
}

bool isLineEndingPair(uint8_t first, uint8_t second) {
    if (first != '\r' && first != '\n') return false;
    if (second != '\r' && second != '\n') return false;
    if (first == second) return false;
    return true;
}

std::optional<uint8_t> charToDigit(char c, uint8_t radix) {
    uint8_t digit;
    if (c >= '0' && c <= '9') {
        digit = static_cast<uint8_t>(c - '0');
    } else if (c >= 'a' && c <= 'z') {
        digit = static_cast<uint8_t>(c - 'a' + 10);
    } else if (c >= 'A' && c <= 'Z') {
        digit = static_cast<uint8_t>(c - 'A' + 10);
    } else {
        return std::nullopt;
    }
    if (digit >= radix) return std::nullopt;
    return digit;
}

char asciiToLower(char c) {
    if (c >= 'A' && c <= 'Z') return static_cast<char>(c + ('a' - 'A'));
    return c;
}

bool asciiIsAlphabetic(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool asciiIsAlphanumeric(char c) {
    return asciiIsAlphabetic(c) || asciiIsDigit(c);
}

bool asciiIsDigit(char c) {
    return c >= '0' && c <= '9';
}

bool asciiEqlIgnoreCase(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); i++) {
        if (asciiToLower(a[i]) != asciiToLower(b[i])) return false;
    }
    return true;
}

std::string_view SplitAny::first() {
    return next().value();
}

std::optional<std::string_view> SplitAny::next() {
    if (!index.has_value()) return std::nullopt;
    size_t start = *index;
    size_t end_pos = buffer.size();
    for (size_t i = start; i < buffer.size(); i++) {
        for (char delimiter : delimiters) {
            if (buffer[i] == delimiter) {
                end_pos = i;
                index = i + 1;
                return buffer.substr(start, end_pos - start);
            }
        }
    }
    index = std::nullopt;
    return buffer.substr(start, end_pos - start);
}

SplitAny splitAny(std::string_view buffer, std::string_view delimiters) {
    SplitAny it;
    it.buffer = buffer;
    it.delimiters = delimiters;
    it.index = 0;
    return it;
}

bool asciiIsWhitespace(uint8_t c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == 0x0b || c == 0x0c;
}

bool asciiEndsWithIgnoreCase(std::string_view str, std::string_view suffix) {
    if (suffix.size() > str.size()) return false;
    return asciiEqlIgnoreCase(str.substr(str.size() - suffix.size()), suffix);
}

std::optional<std::string_view> TokenizeAny::next() {
    while (index < buffer.size()) {
        bool is_delimiter = false;
        for (char delimiter : delimiters) {
            if (buffer[index] == delimiter) {
                is_delimiter = true;
                break;
            }
        }
        if (!is_delimiter) break;
        index += 1;
    }
    if (index == buffer.size()) return std::nullopt;
    size_t start = index;
    size_t end = start;
    while (end < buffer.size()) {
        bool is_delimiter = false;
        for (char delimiter : delimiters) {
            if (buffer[end] == delimiter) {
                is_delimiter = true;
                break;
            }
        }
        if (is_delimiter) break;
        end += 1;
    }
    index = end;
    return buffer.substr(start, end - start);
}

std::string_view TokenizeAny::rest() const {
    size_t i = index;
    while (i < buffer.size()) {
        bool is_delimiter = false;
        for (char delimiter : delimiters) {
            if (buffer[i] == delimiter) {
                is_delimiter = true;
                break;
            }
        }
        if (!is_delimiter) break;
        i += 1;
    }
    return buffer.substr(i);
}

TokenizeAny tokenizeAny(std::string_view buffer, std::string_view delimiters) {
    TokenizeAny it;
    it.buffer = buffer;
    it.delimiters = delimiters;
    it.index = 0;
    return it;
}

bool parseUnsigned(std::string_view buf, uint8_t base, size_t &out) {
    if (buf.empty()) return false;
    uint8_t buf_base = base;
    std::string_view buf_start = buf;
    if (base == 0) {
        buf_base = 10;
        if (buf.size() > 2 && buf[0] == '0') {
            char c = asciiToLower(buf[1]);
            if (c == 'b') {
                buf_base = 2;
                buf_start = buf.substr(2);
            } else if (c == 'o') {
                buf_base = 8;
                buf_start = buf.substr(2);
            } else if (c == 'x') {
                buf_base = 16;
                buf_start = buf.substr(2);
            }
        }
    }
    if (buf_start[0] == '_' || buf_start[buf_start.size() - 1] == '_') return false;
    size_t accumulate = 0;
    const size_t max = std::numeric_limits<size_t>::max();
    for (char c : buf_start) {
        if (c == '_') continue;
        std::optional<uint8_t> digit_opt = charToDigit(c, buf_base);
        if (!digit_opt.has_value()) return false;
        uint8_t digit = *digit_opt;
        if (accumulate != 0) {
            if (accumulate > max / buf_base) return false;
            accumulate *= buf_base;
        }
        if (static_cast<size_t>(digit) > max - accumulate) return false;
        accumulate += digit;
    }
    out = accumulate;
    return true;
}

std::optional<uint8_t> utf8Encode(uint32_t c, uint8_t out[4]) {
    if (c < 0x80) {
        out[0] = static_cast<uint8_t>(c);
        return 1;
    }
    if (c < 0x800) {
        out[0] = static_cast<uint8_t>(0xc0 | (c >> 6));
        out[1] = static_cast<uint8_t>(0x80 | (c & 0x3f));
        return 2;
    }
    if (c < 0x10000) {
        if (c >= 0xd800 && c <= 0xdfff) return std::nullopt;
        out[0] = static_cast<uint8_t>(0xe0 | (c >> 12));
        out[1] = static_cast<uint8_t>(0x80 | ((c >> 6) & 0x3f));
        out[2] = static_cast<uint8_t>(0x80 | (c & 0x3f));
        return 3;
    }
    if (c < 0x110000) {
        out[0] = static_cast<uint8_t>(0xf0 | (c >> 18));
        out[1] = static_cast<uint8_t>(0x80 | ((c >> 12) & 0x3f));
        out[2] = static_cast<uint8_t>(0x80 | ((c >> 6) & 0x3f));
        out[3] = static_cast<uint8_t>(0x80 | (c & 0x3f));
        return 4;
    }
    return std::nullopt;
}

Reader Reader::fixed(std::string_view bytes) {
    Reader r;
    r.buffer = reinterpret_cast<const uint8_t *>(bytes.data());
    r.seek = 0;
    r.end = bytes.size();
    return r;
}

Reader::Error Reader::takeArray(size_t n, const uint8_t **out) {
    if (n > end - seek) return Error::EndOfStream;
    *out = buffer + seek;
    seek += n;
    return Error::Ok;
}

Reader::Error Reader::takeByte(uint8_t &out) {
    if (seek >= end) return Error::EndOfStream;
    out = buffer[seek];
    seek += 1;
    return Error::Ok;
}

Reader::Error Reader::discardAll(size_t n) {
    if (n > end - seek) {
        seek = end;
        return Error::EndOfStream;
    }
    seek += n;
    return Error::Ok;
}

Reader::Error Reader::readSliceAll(uint8_t *out, size_t len) {
    size_t available = end - seek;
    size_t n = len < available ? len : available;
    if (n > 0) std::memcpy(out, buffer + seek, n);
    seek += n;
    if (n != len) return Error::EndOfStream;
    return Error::Ok;
}

bool Reader::hostLittleEndian() {
    uint16_t one = 1;
    return *reinterpret_cast<const uint8_t *>(&one) == 1;
}

Writer Writer::fixed(uint8_t *buffer, size_t len) {
    Writer w;
    w.buffer = buffer;
    w.capacity = len;
    w.pos = 0;
    return w;
}

Writer::Error Writer::writeAll(std::string_view bytes) {
    if (bytes.empty()) return Error::Ok;
    size_t dest = capacity - pos;
    size_t n = bytes.size() < dest ? bytes.size() : dest;
    if (n > 0) std::memcpy(buffer + pos, bytes.data(), n);
    pos += n;
    if (bytes.size() > dest) return Error::WriteFailed;
    return Error::Ok;
}

} // namespace utils
} // namespace rc
