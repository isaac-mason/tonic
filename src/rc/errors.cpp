#include "rc/errors.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <io.h>
#define RC_ISATTY _isatty
#define RC_FILENO _fileno
#else
#include <unistd.h>
#define RC_ISATTY isatty
#define RC_FILENO fileno
#endif

#include "rc/bmp.h"
#include "rc/code_pages.h"
#include "rc/files.h"
#include "rc/ico.h"
#include "rc/lang.h"
#include "rc/lex.h"
#include "rc/parse.h"
#include "rc/rc.h"
#include "rc/res.h"
#include "rc/source_mapping.h"
#include "rc/utils.h"

namespace rc {
namespace errors {

namespace {

constexpr size_t max_source_line_codepoints = 120;
constexpr size_t max_source_line_bytes = max_source_line_codepoints * 4;
constexpr std::string_view truncated_str = "<...truncated...>";

void appendF(std::string &out, const char *format, ...) {
    va_list args;
    va_start(args, format);
    va_list args_copy;
    va_copy(args_copy, args);
    int len = std::vsnprintf(nullptr, 0, format, args_copy);
    va_end(args_copy);
    if (len < 0) {
        va_end(args);
        return;
    }
    std::vector<char> buffer(static_cast<size_t>(len) + 1);
    std::vsnprintf(buffer.data(), buffer.size(), format, args);
    va_end(args);
    out.append(buffer.data(), static_cast<size_t>(len));
}

/// Reproduces std.unicode.utf8Decode.
uint32_t utf8Decode(std::string_view bytes) {
    auto decode2 = [](uint8_t b0, uint8_t b1) -> uint32_t {
        assert((b0 & 0b11100000) == 0b11000000);
        uint32_t value = b0 & 0b00011111;
        if ((b1 & 0b11000000) != 0b10000000) return 0;
        value <<= 6;
        value |= b1 & 0b00111111;
        if (value < 0x80) return 0;
        return value;
    };
    auto decode3AllowSurrogateHalf = [](uint8_t b0, uint8_t b1, uint8_t b2) -> uint32_t {
        assert((b0 & 0b11110000) == 0b11100000);
        uint32_t value = b0 & 0b00001111;
        if ((b1 & 0b11000000) != 0b10000000) return 0;
        value <<= 6;
        value |= b1 & 0b00111111;
        if ((b2 & 0b11000000) != 0b10000000) return 0;
        value <<= 6;
        value |= b2 & 0b00111111;
        if (value < 0x800) return 0;
        return value;
    };
    auto decode4 = [](uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3) -> uint32_t {
        assert((b0 & 0b11111000) == 0b11110000);
        uint32_t value = b0 & 0b00000111;
        if ((b1 & 0b11000000) != 0b10000000) return 0;
        value <<= 6;
        value |= b1 & 0b00111111;
        if ((b2 & 0b11000000) != 0b10000000) return 0;
        value <<= 6;
        value |= b2 & 0b00111111;
        if ((b3 & 0b11000000) != 0b10000000) return 0;
        value <<= 6;
        value |= b3 & 0b00111111;
        if (value < 0x10000) return 0;
        if (value > 0x10FFFF) return 0;
        return value;
    };
    switch (bytes.size()) {
    case 1: return static_cast<uint8_t>(bytes[0]);
    case 2: return decode2(static_cast<uint8_t>(bytes[0]), static_cast<uint8_t>(bytes[1]));
    case 3: {
        uint32_t value = decode3AllowSurrogateHalf(
            static_cast<uint8_t>(bytes[0]), static_cast<uint8_t>(bytes[1]), static_cast<uint8_t>(bytes[2]));
        if (value >= 0xd800 && value <= 0xdfff) return 0;
        return value;
    }
    case 4:
        return decode4(
            static_cast<uint8_t>(bytes[0]), static_cast<uint8_t>(bytes[1]),
            static_cast<uint8_t>(bytes[2]), static_cast<uint8_t>(bytes[3]));
    default:
        return 0;
    }
}

bool asciiIsPrint(uint8_t c) {
    return c >= ' ' && c <= '~';
}

/// Reproduces std.ascii.hexEscape with .upper.
std::string hexEscapeUpper(std::string_view bytes) {
    static constexpr char charset[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(bytes.size());
    for (char ch : bytes) {
        uint8_t c = static_cast<uint8_t>(ch);
        if (asciiIsPrint(c)) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('\\');
            out.push_back('x');
            out.push_back(charset[c >> 4]);
            out.push_back(charset[c & 15]);
        }
    }
    return out;
}

/// Reproduces errors.codepointForDisplay.
std::optional<uint32_t> codepointForDisplay(code_pages::Codepoint codepoint) {
    uint32_t value = codepoint.value;
    if ((value >= 0x00 && value <= 0x08) || (value >= 0x0E && value <= 0x1F) ||
        value == 0x7F || value == code_pages::Codepoint::invalid) {
        return 0xFFFD;
    }
    if (value == '\r') return std::nullopt;
    if (value == '\t' || value == 0x0B || value == 0x0C) return ' ';
    return value;
}

/// Reproduces errors.ErrorDetails.formatToken.
std::string fmtToken(const ErrorDetails &self, std::string_view source) {
    if (self.token.id == lex::Token::Id::eof) {
        return lex::nameForErrorDisplay(self.token.id);
    }
    std::string_view slice = self.token.slice(source);
    std::string out;
    size_t src_i = 0;
    while (src_i < slice.size()) {
        std::optional<code_pages::Codepoint> codepoint = code_pages::codepointAt(self.code_page, src_i, slice);
        if (!codepoint.has_value()) break;
        size_t byte_len = codepoint->byte_len;
        std::optional<uint32_t> display_codepoint = codepointForDisplay(*codepoint);
        src_i += byte_len;
        if (!display_codepoint.has_value()) continue;
        uint8_t buf[4];
        std::optional<uint8_t> utf8_len = utils::utf8Encode(*display_codepoint, buf);
        if (!utf8_len.has_value()) continue;
        out.append(reinterpret_cast<const char *>(buf), *utf8_len);
    }
    return out;
}

const char *fileOpenErrorName(ErrorDetails::FileOpenError::FileOpenErrorEnum err) {
    switch (err) {
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::SystemResources: return "SystemResources";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::AccessDenied: return "AccessDenied";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::PermissionDenied: return "PermissionDenied";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::Streaming: return "Streaming";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::PipeBusy: return "PipeBusy";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::NoDevice: return "NoDevice";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::NetworkNotFound: return "NetworkNotFound";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::AntivirusInterference: return "AntivirusInterference";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::SymLinkLoop: return "SymLinkLoop";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::ProcessFdQuotaExceeded: return "ProcessFdQuotaExceeded";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::SystemFdQuotaExceeded: return "SystemFdQuotaExceeded";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::FileNotFound: return "FileNotFound";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::FileTooBig: return "FileTooBig";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::IsDir: return "IsDir";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::NoSpaceLeft: return "NoSpaceLeft";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::NotDir: return "NotDir";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::PathAlreadyExists: return "PathAlreadyExists";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::ReadOnlyFileSystem: return "ReadOnlyFileSystem";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::DeviceBusy: return "DeviceBusy";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::FileLocksUnsupported: return "FileLocksUnsupported";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::FileBusy: return "FileBusy";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::WouldBlock: return "WouldBlock";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::NameTooLong: return "NameTooLong";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::BadPathName: return "BadPathName";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::Canceled: return "Canceled";
    case ErrorDetails::FileOpenError::FileOpenErrorEnum::Unexpected: return "Unexpected";
    }
    return "Unexpected";
}

const char *iconReadErrorName(ErrorDetails::IconReadError::IconReadErrorEnum err) {
    switch (err) {
    case ErrorDetails::IconReadError::IconReadErrorEnum::OutOfMemory: return "OutOfMemory";
    case ErrorDetails::IconReadError::IconReadErrorEnum::InvalidHeader: return "InvalidHeader";
    case ErrorDetails::IconReadError::IconReadErrorEnum::InvalidImageType: return "InvalidImageType";
    case ErrorDetails::IconReadError::IconReadErrorEnum::ImpossibleDataSize: return "ImpossibleDataSize";
    case ErrorDetails::IconReadError::IconReadErrorEnum::UnexpectedEOF: return "UnexpectedEOF";
    case ErrorDetails::IconReadError::IconReadErrorEnum::ReadFailed: return "ReadFailed";
    }
    return "ReadFailed";
}

const char *iconTypeName(ErrorDetails::IconReadError::IconType type) {
    switch (type) {
    case ErrorDetails::IconReadError::IconType::cursor: return "cursor";
    case ErrorDetails::IconReadError::IconType::icon: return "icon";
    }
    return "icon";
}

const char *iconTypeName(ErrorDetails::IconDirContext::IconType type) {
    switch (type) {
    case ErrorDetails::IconDirContext::IconType::cursor: return "cursor";
    case ErrorDetails::IconDirContext::IconType::icon: return "icon";
    }
    return "icon";
}

const char *imageFormatName(ico::ImageFormat format) {
    switch (format) {
    case ico::ImageFormat::dib: return "dib";
    case ico::ImageFormat::png: return "png";
    case ico::ImageFormat::riff: return "riff";
    }
    return "dib";
}

const char *bmpReadErrorName(ErrorDetails::BitmapReadError::BitmapReadErrorEnum err) {
    switch (err) {
    case ErrorDetails::BitmapReadError::BitmapReadErrorEnum::ReadFailed: return "ReadFailed";
    case ErrorDetails::BitmapReadError::BitmapReadErrorEnum::UnexpectedEOF: return "UnexpectedEOF";
    case ErrorDetails::BitmapReadError::BitmapReadErrorEnum::InvalidFileHeader: return "InvalidFileHeader";
    case ErrorDetails::BitmapReadError::BitmapReadErrorEnum::ImpossiblePixelDataOffset: return "ImpossiblePixelDataOffset";
    case ErrorDetails::BitmapReadError::BitmapReadErrorEnum::UnknownBitmapVersion: return "UnknownBitmapVersion";
    case ErrorDetails::BitmapReadError::BitmapReadErrorEnum::InvalidBitsPerPixel: return "InvalidBitsPerPixel";
    case ErrorDetails::BitmapReadError::BitmapReadErrorEnum::TooManyColorsInPalette: return "TooManyColorsInPalette";
    case ErrorDetails::BitmapReadError::BitmapReadErrorEnum::MissingBitfieldMasks: return "MissingBitfieldMasks";
    }
    return "ReadFailed";
}

const char *acceleratorErrorName(ErrorDetails::AcceleratorError::AcceleratorErrorEnum err) {
    switch (err) {
    case ErrorDetails::AcceleratorError::AcceleratorErrorEnum::EmptyAccelerator: return "EmptyAccelerator";
    case ErrorDetails::AcceleratorError::AcceleratorErrorEnum::AcceleratorTooLong: return "AcceleratorTooLong";
    case ErrorDetails::AcceleratorError::AcceleratorErrorEnum::InvalidControlCharacter: return "InvalidControlCharacter";
    case ErrorDetails::AcceleratorError::AcceleratorErrorEnum::ControlCharacterOutOfRange: return "ControlCharacterOutOfRange";
    }
    return "EmptyAccelerator";
}

const char *statementWithU16ParamName(ErrorDetails::StatementWithU16Param param) {
    switch (param) {
    case ErrorDetails::StatementWithU16Param::fileversion: return "fileversion";
    case ErrorDetails::StatementWithU16Param::productversion: return "productversion";
    case ErrorDetails::StatementWithU16Param::language: return "language";
    }
    return "fileversion";
}

const char *menuOrClassName(ErrorDetails::MenuOrClass value) {
    switch (value) {
    case ErrorDetails::MenuOrClass::class_: return "class";
    case ErrorDetails::MenuOrClass::menu: return "menu";
    }
    return "menu";
}

/// Reproduces @tagName on code_pages.CodePage.
const char *codePageTagName(code_pages::CodePage code_page) {
    static constexpr const char *names[] = {
        "windows1252", "utf8", "ibm037", "ibm437", "ibm500", "asmo708", "asmo449plus",
        "transparent_arabic", "dos720", "ibm737", "ibm775", "ibm850", "ibm852", "ibm855",
        "ibm857", "ibm00858", "ibm860", "ibm861", "dos862", "ibm863", "ibm864", "ibm865",
        "cp866", "ibm869", "ibm870", "windows874", "cp875", "shift_jis", "gb2312",
        "ks_c_5601_1987", "big5", "ibm1026", "ibm01047", "ibm01140", "ibm01141", "ibm01142",
        "ibm01143", "ibm01144", "ibm01145", "ibm01146", "ibm01147", "ibm01148", "ibm01149",
        "utf16", "utf16_fffe", "windows1250", "windows1251", "windows1253", "windows1254",
        "windows1255", "windows1256", "windows1257", "windows1258", "johab", "macintosh",
        "x_mac_japanese", "x_mac_chinesetrad", "x_mac_korean", "x_mac_arabic", "x_mac_hebrew",
        "x_mac_greek", "x_mac_cyrillic", "x_mac_chinesesimp", "x_mac_romanian", "x_mac_ukranian",
        "x_mac_thai", "x_mac_ce", "x_mac_icelandic", "x_mac_turkish", "x_mac_croatian",
        "utf32", "utf32_be", "x_chinese_cns", "x_cp20001", "x_chinese_eten", "x_cp20003",
        "x_cp20004", "x_cp20005", "x_ia5", "x_ia5_german", "x_ia5_swedish", "x_ia5_norwegian",
        "us_ascii", "x_cp20261", "x_cp20269", "ibm273", "ibm277", "ibm278", "ibm280", "ibm284",
        "ibm285", "ibm290", "ibm297", "ibm420", "ibm423", "ibm424", "x_ebcdic_korean_extended",
        "ibm_thai", "koi8_r", "ibm871", "ibm880", "ibm905", "ibm00924", "euc_jp_jis", "x_cp20936",
        "x_cp20949", "cp1025", "koi8_u", "iso8859_1", "iso8859_2", "iso8859_3", "iso8859_4",
        "iso8859_5", "iso8859_6", "iso8859_7", "iso8859_8", "iso8859_9", "iso8859_13",
        "iso8859_15", "x_europa", "is8859_8_i", "iso2022_jp", "cs_iso2022_jp",
        "iso2022_jp_jis_x", "iso2022_kr", "x_cp50227", "iso2022_chinesetrad",
        "ebcdic_jp_katakana_extended", "ebcdic_us_ca_jp", "ebcdic_kr_extended",
        "ebcdic_chinesesimp_extended", "ebcdic_chinesesimp", "ebcdic_us_ca_chinesetrad",
        "ebcdic_jp_latin_extended", "euc_jp", "euc_cn", "euc_kr", "euc_chinesetrad",
        "hz_gb2312", "gb18030", "x_iscii_de", "x_iscii_be", "x_iscii_ta", "x_iscii_te",
        "x_iscii_as", "x_iscii_or", "x_iscii_ka", "x_iscii_ma", "x_iscii_gu", "x_iscii_pa",
        "utf7",
    };
    return names[static_cast<size_t>(code_page)];
}

std::string languageFormat(res::Language language) {
    char buf[256];
    utils::Writer w = utils::Writer::fixed(reinterpret_cast<uint8_t *>(buf), sizeof(buf));
    utils::Writer::Error err = language.format(&w);
    if (err != utils::Writer::Error::Ok) return std::string();
    return std::string(buf, w.pos);
}

std::string renderErrorDetails(
    const ErrorDetails &self, std::string_view source,
    const std::vector<std::string_view> &strings) {
    std::string out;
    switch (self.err) {
    case ErrorDetails::Error::unfinished_string_literal:
        out += "unfinished string literal at '";
        out += fmtToken(self, source);
        out += "', expected closing '\"'";
        break;
    case ErrorDetails::Error::string_literal_too_long:
        appendF(out, "string literal too long (max is currently %u characters)", self.extra.number);
        break;
    case ErrorDetails::Error::invalid_number_with_exponent: {
        std::string_view slice = self.token.slice(source);
        out += "base 10 number literal with exponent is not allowed: ";
        out.append(slice.data(), slice.size());
        break;
    }
    case ErrorDetails::Error::invalid_digit_character_in_number_literal:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "non-ASCII digit characters are not allowed in number literals";
            break;
        case ErrorDetails::Type::note:
            out += "the Win32 RC compiler allows non-ASCII digit characters, but will miscompile them";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::illegal_byte:
        appendF(out, "character '%s' is not allowed", hexEscapeUpper(self.token.slice(source)).c_str());
        break;
    case ErrorDetails::Error::illegal_byte_outside_string_literals:
        appendF(out, "character '%s' is not allowed outside of string literals",
            hexEscapeUpper(self.token.slice(source)).c_str());
        break;
    case ErrorDetails::Error::illegal_codepoint_outside_string_literals: {
        uint32_t codepoint = utf8Decode(self.token.slice(source));
        appendF(out, "codepoint <U+%04X> is not allowed outside of string literals", codepoint);
        break;
    }
    case ErrorDetails::Error::illegal_byte_order_mark:
        out += "byte order mark <U+FEFF> is not allowed";
        break;
    case ErrorDetails::Error::illegal_private_use_character:
        out += "private use character <U+E000> is not allowed";
        break;
    case ErrorDetails::Error::found_c_style_escaped_quote:
        out += "escaping quotes with \\\" is not allowed (use \"\" instead)";
        break;
    case ErrorDetails::Error::code_page_pragma_missing_left_paren:
        out += "expected left parenthesis after 'code_page' in #pragma code_page";
        break;
    case ErrorDetails::Error::code_page_pragma_missing_right_paren:
        out += "expected right parenthesis after '<number>' in #pragma code_page";
        break;
    case ErrorDetails::Error::code_page_pragma_invalid_code_page:
        out += "invalid or unknown code page in #pragma code_page";
        break;
    case ErrorDetails::Error::code_page_pragma_not_integer:
        out += "code page is not a valid integer in #pragma code_page";
        break;
    case ErrorDetails::Error::code_page_pragma_overflow:
        out += "code page too large in #pragma code_page";
        break;
    case ErrorDetails::Error::code_page_pragma_unsupported_code_page: {
        std::string_view token_slice = self.token.slice(source);
        size_t paren_pos = token_slice.find('(');
        assert(paren_pos != std::string_view::npos);
        size_t number_start = paren_pos + 1;
        while (number_start < token_slice.size() && utils::asciiIsWhitespace(static_cast<uint8_t>(token_slice[number_start]))) {
            number_start += 1;
        }
        size_t number_len = 0;
        while (number_start + number_len < token_slice.size() &&
               utils::asciiIsDigit(token_slice[number_start + number_len])) {
            number_len += 1;
        }
        size_t number = 0;
        [[maybe_unused]] bool parsed = utils::parseUnsigned(token_slice.substr(number_start, number_len), 10, number);
        assert(parsed);
        code_pages::CodePage code_page{};
        [[maybe_unused]] code_pages::GetByIdentifierError id_err =
            code_pages::getByIdentifier(static_cast<uint16_t>(number), code_page);
        assert(id_err == code_pages::GetByIdentifierError::Ok);
        out += "unsupported code page '";
        out += codePageTagName(code_page);
        appendF(out, " (id=%zu)' in #pragma code_page", number);
        break;
    }
    case ErrorDetails::Error::unfinished_raw_data_block:
        out += "unfinished raw data block at '";
        out += fmtToken(self, source);
        out += "', expected closing '}' or 'END'";
        break;
    case ErrorDetails::Error::unfinished_string_table_block:
        out += "unfinished STRINGTABLE block at '";
        out += fmtToken(self, source);
        out += "', expected closing '}' or 'END'";
        break;
    case ErrorDetails::Error::expected_token:
        appendF(out, "expected '%s', got '%s'",
            lex::nameForErrorDisplay(self.extra.expected), fmtToken(self, source).c_str());
        break;
    case ErrorDetails::Error::expected_something_else: {
        out += "expected ";
        char buf[512];
        utils::Writer w = utils::Writer::fixed(reinterpret_cast<uint8_t *>(buf), sizeof(buf));
        (void)self.extra.expected_types.writeCommaSeparated(&w);
        out.append(buf, w.pos);
        out += "; got '";
        out += fmtToken(self, source);
        out += "'";
        break;
    }
    case ErrorDetails::Error::resource_type_cant_use_raw_data:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            appendF(out, "expected '<filename>', found '%s' (resource type '%s' can't use raw data)",
                fmtToken(self, source).c_str(), rc::nameForErrorDisplay(self.extra.resource));
            break;
        case ErrorDetails::Type::note:
            appendF(out, "if '%s' is intended to be a filename, it must be specified as a quoted string literal",
                fmtToken(self, source).c_str());
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::id_must_be_ordinal:
        appendF(out, "id of resource type '%s' must be an ordinal (u16), got '%s'",
            rc::nameForErrorDisplay(self.extra.resource), fmtToken(self, source).c_str());
        break;
    case ErrorDetails::Error::name_or_id_not_allowed:
        appendF(out, "name or id is not allowed for resource type '%s'",
            rc::nameForErrorDisplay(self.extra.resource));
        break;
    case ErrorDetails::Error::string_resource_as_numeric_type:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "the number 6 (RT_STRING) cannot be used as a resource type";
            break;
        case ErrorDetails::Type::note:
            out += "using RT_STRING directly likely results in an invalid .res file, use a STRINGTABLE instead";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::ascii_character_not_equivalent_to_virtual_key_code:
        out += "ASCII character not equivalent to virtual key code";
        break;
    case ErrorDetails::Error::empty_menu_not_allowed:
        out += "empty menu of type '";
        out += fmtToken(self, source);
        out += "' not allowed";
        break;
    case ErrorDetails::Error::rc_would_miscompile_version_value_padding:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "the padding before this quoted string value would be miscompiled by the Win32 RC compiler";
            break;
        case ErrorDetails::Type::note:
            out += "to avoid the potential miscompilation, consider adding a comma between the key and the quoted string";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::rc_would_miscompile_version_value_byte_count:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "the byte count of this value would be miscompiled by the Win32 RC compiler";
            break;
        case ErrorDetails::Type::note:
            out += "to avoid the potential miscompilation, do not mix numbers and strings within a value";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::code_page_pragma_in_included_file:
        out += "#pragma code_page is not supported in an included resource file";
        break;
    case ErrorDetails::Error::nested_resource_level_exceeds_max:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning: {
            uint32_t max = 0;
            switch (self.extra.resource) {
            case rc::ResourceType::versioninfo: max = parse::max_nested_version_level; break;
            case rc::ResourceType::menu:
            case rc::ResourceType::menuex: max = parse::max_nested_menu_level; break;
            default: assert(false); break;
            }
            appendF(out, "%s contains too many nested children (max is %u)",
                rc::nameForErrorDisplay(self.extra.resource), max);
            break;
        }
        case ErrorDetails::Type::note:
            appendF(out, "max %s nesting level exceeded here", rc::nameForErrorDisplay(self.extra.resource));
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::too_many_dialog_controls_or_toolbar_buttons: {
        const char *what = self.extra.resource == rc::ResourceType::toolbar ? "buttons" : "controls";
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            appendF(out, "%s contains too many %s (max is 65535)",
                rc::nameForErrorDisplay(self.extra.resource), what);
            break;
        case ErrorDetails::Type::note:
            appendF(out, "maximum number of %s exceeded here", what);
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    }
    case ErrorDetails::Error::nested_expression_level_exceeds_max:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            appendF(out, "expression contains too many syntax levels (max is %u)", parse::max_nested_expression_level);
            break;
        case ErrorDetails::Type::note:
            out += "maximum expression level exceeded here";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::close_paren_expression:
        out += "the Win32 RC compiler would accept ')' as a valid expression, but it would be skipped over and potentially lead to unexpected outcomes";
        break;
    case ErrorDetails::Error::unary_plus_expression:
        out += "the Win32 RC compiler may accept '+' as a unary operator here, but it is not supported in this implementation; consider omitting the unary +";
        break;
    case ErrorDetails::Error::rc_could_miscompile_control_params:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "this token could be erroneously skipped over by the Win32 RC compiler";
            break;
        case ErrorDetails::Type::note:
            out += "to avoid the potential miscompilation, consider adding a comma after the style parameter";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::dangling_literal_at_eof:
        out += "dangling literal at end-of-file; this is not a problem, but it is likely a mistake";
        break;
    case ErrorDetails::Error::disjoint_code_page:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "#pragma code_page as the first thing in the .rc script can cause the input and output code pages to become out-of-sync";
            break;
        case ErrorDetails::Type::note:
            out += "to avoid unexpected behavior, add a comment (or anything else) above the #pragma code_page line";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::string_already_defined:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            appendF(out, "string with id %u (0x%X) already defined for language ",
                static_cast<unsigned>(self.extra.string_and_language.id),
                static_cast<unsigned>(self.extra.string_and_language.id));
            out += languageFormat(self.extra.string_and_language.language);
            break;
        case ErrorDetails::Type::note:
            appendF(out, "previous definition of string with id %u (0x%X) here",
                static_cast<unsigned>(self.extra.string_and_language.id),
                static_cast<unsigned>(self.extra.string_and_language.id));
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::font_id_already_defined:
        switch (self.type) {
        case ErrorDetails::Type::err:
            appendF(out, "font with id %u already defined", self.extra.number);
            break;
        case ErrorDetails::Type::warning:
            appendF(out, "skipped duplicate font with id %u", self.extra.number);
            break;
        case ErrorDetails::Type::note:
            appendF(out, "previous definition of font with id %u here", self.extra.number);
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::file_open_error: {
        std::string_view filename = strings[self.extra.file_open_error.filename_string_index];
        out += "unable to open file '";
        out.append(filename.data(), filename.size());
        out += "': ";
        out += fileOpenErrorName(self.extra.file_open_error.err);
        break;
    }
    case ErrorDetails::Error::invalid_accelerator_key:
        appendF(out, "invalid accelerator key '%s': %s",
            fmtToken(self, source).c_str(), acceleratorErrorName(self.extra.accelerator_error.err));
        break;
    case ErrorDetails::Error::accelerator_type_required:
        out += "accelerator type [ASCII or VIRTKEY] required when key is an integer";
        break;
    case ErrorDetails::Error::accelerator_shift_or_control_without_virtkey:
        out += "SHIFT or CONTROL used without VIRTKEY";
        break;
    case ErrorDetails::Error::rc_would_miscompile_control_padding:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "the padding before this control would be miscompiled by the Win32 RC compiler (it would insert 2 extra bytes of padding)";
            break;
        case ErrorDetails::Type::note:
            out += "to avoid the potential miscompilation, consider adding one more byte to the control data of the control preceding this one";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::rc_would_miscompile_control_class_ordinal:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "the control class of this CONTROL would be miscompiled by the Win32 RC compiler";
            break;
        case ErrorDetails::Type::note:
            out += "to avoid the potential miscompilation, consider specifying the control class using a string (BUTTON, EDIT, etc) instead of a number";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::rc_would_error_on_icon_dir:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            appendF(out, "the resource at index %u of this %s has the format '%s'; this would be an error in the Win32 RC compiler",
                static_cast<unsigned>(self.extra.icon_dir.index),
                iconTypeName(self.extra.icon_dir.icon_type),
                imageFormatName(self.extra.icon_dir.icon_format));
            break;
        case ErrorDetails::Type::note:
            out += "animated RIFF icons within resource groups may not be well supported, consider using an animated icon file (.ani) instead";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::format_not_supported_in_icon_dir:
        appendF(out, "resource with format '%s' (at index %u) is not allowed in %s resource groups",
            imageFormatName(self.extra.icon_dir.icon_format),
            static_cast<unsigned>(self.extra.icon_dir.index),
            iconTypeName(self.extra.icon_dir.icon_type));
        break;
    case ErrorDetails::Error::icon_dir_and_resource_type_mismatch: {
        rc::ResourceType unexpected_type = self.extra.resource == rc::ResourceType::icon
            ? rc::ResourceType::cursor
            : rc::ResourceType::icon;
        appendF(out, "resource type '%s' does not match type '%s' specified in the file",
            rc::nameForErrorDisplay(self.extra.resource), rc::nameForErrorDisplay(unexpected_type));
        break;
    }
    case ErrorDetails::Error::icon_read_error: {
        std::string_view filename = strings[self.extra.icon_read_error.filename_string_index];
        out += "unable to read ";
        out += iconTypeName(self.extra.icon_read_error.icon_type);
        out += " file '";
        out.append(filename.data(), filename.size());
        out += "': ";
        out += iconReadErrorName(self.extra.icon_read_error.err);
        break;
    }
    case ErrorDetails::Error::rc_would_error_on_bitmap_version:
        switch (self.type) {
        case ErrorDetails::Type::err:
            appendF(out, "the DIB at index %u of this %s is of version '%s'; this version is no longer allowed and should be upgraded to '%s'",
                static_cast<unsigned>(self.extra.icon_dir.index),
                iconTypeName(self.extra.icon_dir.icon_type),
                ico::nameForErrorDisplay(self.extra.icon_dir.bitmap_version),
                ico::nameForErrorDisplay(ico::BitmapHeader::Version::nt3_1));
            break;
        case ErrorDetails::Type::warning:
            appendF(out, "the DIB at index %u of this %s is of version '%s'; this would be an error in the Win32 RC compiler",
                static_cast<unsigned>(self.extra.icon_dir.index),
                iconTypeName(self.extra.icon_dir.icon_type),
                ico::nameForErrorDisplay(self.extra.icon_dir.bitmap_version));
            break;
        case ErrorDetails::Type::note:
            assert(false);
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::max_icon_ids_exhausted:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "maximum global icon/cursor ids exhausted (max is 65534)";
            break;
        case ErrorDetails::Type::note:
            appendF(out, "maximum icon/cursor id exceeded at index %u of this %s",
                static_cast<unsigned>(self.extra.icon_dir.index),
                iconTypeName(self.extra.icon_dir.icon_type));
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::bmp_read_error: {
        std::string_view filename = strings[self.extra.bmp_read_error.filename_string_index];
        out += "invalid bitmap file '";
        out.append(filename.data(), filename.size());
        out += "': ";
        out += bmpReadErrorName(self.extra.bmp_read_error.err);
        break;
    }
    case ErrorDetails::Error::bmp_ignored_palette_bytes: {
        std::string_view bytes = strings[self.extra.number];
        uint64_t ignored_bytes = utils::readIntNative<uint64_t>(reinterpret_cast<const uint8_t *>(bytes.data()));
        appendF(out, "bitmap has %llu extra bytes preceding the pixel data which will be ignored",
            static_cast<unsigned long long>(ignored_bytes));
        break;
    }
    case ErrorDetails::Error::bmp_missing_palette_bytes: {
        std::string_view bytes = strings[self.extra.number];
        uint64_t missing_bytes = utils::readIntNative<uint64_t>(reinterpret_cast<const uint8_t *>(bytes.data()));
        appendF(out, "bitmap has %llu missing color palette bytes",
            static_cast<unsigned long long>(missing_bytes));
        break;
    }
    case ErrorDetails::Error::rc_would_miscompile_bmp_palette_padding:
        out += "the Win32 RC compiler would erroneously pad out the missing bytes";
        if (self.extra.number != 0) {
            std::string_view bytes = strings[self.extra.number];
            uint64_t miscompiled_bytes = utils::readIntNative<uint64_t>(reinterpret_cast<const uint8_t *>(bytes.data()));
            appendF(out, " (and the added padding bytes would include %llu bytes of the pixel data)",
                static_cast<unsigned long long>(miscompiled_bytes));
        }
        break;
    case ErrorDetails::Error::resource_header_size_exceeds_max:
        out += "resource's header length exceeds maximum of 4294967295 bytes";
        break;
    case ErrorDetails::Error::resource_data_size_exceeds_max:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "resource's data length exceeds maximum of 4294967295 bytes";
            break;
        case ErrorDetails::Type::note:
            out += "maximum data length exceeded here";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::control_extra_data_size_exceeds_max:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "control data length exceeds maximum of 65535 bytes";
            break;
        case ErrorDetails::Type::note:
            out += "maximum control data length exceeded here";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::version_node_size_exceeds_max:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "version node tree size exceeds maximum of 65535 bytes";
            break;
        case ErrorDetails::Type::note:
            out += "maximum tree size exceeded while writing this child";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::fontdir_size_exceeds_max:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "FONTDIR data length exceeds maximum of 4294967295 bytes";
            break;
        case ErrorDetails::Type::note:
            out += "this is likely due to the size of the combined lengths of the device/face names of all FONT resources";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::number_expression_as_filename:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "filename cannot be specified using a number expression, consider using a quoted string instead";
            break;
        case ErrorDetails::Type::note: {
            std::string_view filename = strings[self.extra.number];
            out += "the Win32 RC compiler would evaluate this number expression as the filename '";
            out.append(filename.data(), filename.size());
            out += "'";
            break;
        }
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::control_id_already_defined:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            appendF(out, "control with id %u already defined for this dialog", self.extra.number);
            break;
        case ErrorDetails::Type::note:
            appendF(out, "previous definition of control with id %u here", self.extra.number);
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::invalid_filename: {
        uint32_t disallowed_codepoint = self.extra.number;
        if (disallowed_codepoint < 128 && asciiIsPrint(static_cast<uint8_t>(disallowed_codepoint))) {
            appendF(out, "evaluated filename contains a disallowed character: '%c'",
                static_cast<char>(disallowed_codepoint));
        } else {
            appendF(out, "evaluated filename contains a disallowed codepoint: <U+%04X>", disallowed_codepoint);
        }
        break;
    }
    case ErrorDetails::Error::rc_would_error_u16_with_l_suffix:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            appendF(out, "this %s parameter would be an error in the Win32 RC compiler",
                statementWithU16ParamName(self.extra.statement_with_u16_param));
            break;
        case ErrorDetails::Type::note:
            out += "to avoid the error, remove any L suffixes from numbers within the parameter";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::result_contains_fontdir:
        break;
    case ErrorDetails::Error::rc_would_miscompile_dialog_menu_id:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "the id of this menu would be miscompiled by the Win32 RC compiler";
            break;
        case ErrorDetails::Type::note:
            appendF(out, "the Win32 RC compiler would evaluate the id as the ordinal/number value %u",
                self.extra.number);
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::rc_would_miscompile_dialog_class:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "this class would be miscompiled by the Win32 RC compiler";
            break;
        case ErrorDetails::Type::note:
            appendF(out, "the Win32 RC compiler would evaluate it as the ordinal/number value %u",
                self.extra.number);
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::rc_would_miscompile_dialog_menu_or_class_id_forced_ordinal:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
        case ErrorDetails::Type::hint:
            break;
        case ErrorDetails::Type::note:
            appendF(out, "to avoid the potential miscompilation, only specify one %s per dialog resource",
                menuOrClassName(self.extra.menu_or_class));
            break;
        }
        break;
    case ErrorDetails::Error::rc_would_miscompile_dialog_menu_id_starts_with_digit:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
        case ErrorDetails::Type::hint:
            break;
        case ErrorDetails::Type::note:
            out += "to avoid the potential miscompilation, the first character of the id should not be a digit";
            break;
        }
        break;
    case ErrorDetails::Error::dialog_menu_id_was_uppercased:
        break;
    case ErrorDetails::Error::duplicate_optional_statement_skipped:
        out += "this statement was ignored; when multiple statements of the same type are specified, only the last takes precedence";
        break;
    case ErrorDetails::Error::invalid_digit_character_in_ordinal:
        out += "non-ASCII digit characters are not allowed in ordinal (number) values";
        break;
    case ErrorDetails::Error::rc_would_miscompile_codepoint_whitespace: {
        uint32_t treated_as = self.extra.number >> 8;
        appendF(out, "codepoint U+%04X within a string literal would be miscompiled by the Win32 RC compiler (it would get treated as U+%04X)",
            self.extra.number, treated_as);
        break;
    }
    case ErrorDetails::Error::rc_would_miscompile_codepoint_skip:
        appendF(out, "codepoint U+%04X within a string literal would be miscompiled by the Win32 RC compiler (the codepoint would be missing from the compiled resource)",
            self.extra.number);
        break;
    case ErrorDetails::Error::rc_would_miscompile_codepoint_bom:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            appendF(out, "codepoint U+%04X within a string literal would cause the entire file to be miscompiled by the Win32 RC compiler",
                self.extra.number);
            break;
        case ErrorDetails::Type::note:
            out += "the presence of this codepoint causes all non-ASCII codepoints to be byteswapped by the Win32 RC preprocessor";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::tab_converted_to_spaces:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            out += "the tab character(s) in this string will be converted into a variable number of spaces (determined by the column of the tab character in the .rc file)";
            break;
        case ErrorDetails::Type::note:
            out += "to include the tab character itself in a string, the escape sequence \\t should be used";
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::win32_non_ascii_ordinal:
        switch (self.type) {
        case ErrorDetails::Type::err:
        case ErrorDetails::Type::warning:
            assert(false);
            break;
        case ErrorDetails::Type::note:
            appendF(out, "the Win32 RC compiler would accept this as an ordinal but its value would be %u",
                self.extra.number);
            break;
        case ErrorDetails::Type::hint:
            break;
        }
        break;
    case ErrorDetails::Error::failed_to_open_cwd:
        appendF(out, "failed to open CWD for compilation: %s",
            fileOpenErrorName(self.extra.file_open_error.err));
        break;
    }
    return out;
}

/// Reproduces errors.cellCount.
size_t cellCount(
    code_pages::SupportedCodePage code_page, std::string_view source,
    size_t start_index, size_t end_index) {
    size_t codepoint_count = 0;
    size_t index = start_index;
    while (index < end_index) {
        std::optional<code_pages::Codepoint> codepoint = code_pages::codepointAt(code_page, index, source);
        if (!codepoint.has_value()) break;
        size_t byte_len = codepoint->byte_len;
        std::optional<uint32_t> display_codepoint = codepointForDisplay(*codepoint);
        index += byte_len;
        if (!display_codepoint.has_value()) continue;
        codepoint_count += 1;
        if (codepoint_count >= max_source_line_codepoints + truncated_str.size()) break;
    }
    return codepoint_count;
}

struct VisualLine {
    std::string_view line;
    bool truncated;
};

struct VisualSlice {
    size_t len;
    bool truncated;
};

/// Reproduces errors.writeSourceSlice.
VisualSlice writeSourceSlice(
    uint8_t *buf, std::string_view slice, code_pages::SupportedCodePage code_page) {
    size_t src_i = 0;
    size_t dest_i = 0;
    size_t codepoint_count = 0;
    while (src_i < slice.size()) {
        std::optional<code_pages::Codepoint> codepoint = code_pages::codepointAt(code_page, src_i, slice);
        if (!codepoint.has_value()) break;
        size_t byte_len = codepoint->byte_len;
        std::optional<uint32_t> display_codepoint = codepointForDisplay(*codepoint);
        src_i += byte_len;
        if (!display_codepoint.has_value()) continue;
        codepoint_count += 1;
        if (codepoint_count > max_source_line_codepoints) {
            return VisualSlice{dest_i, true};
        }
        std::optional<uint8_t> utf8_len = utils::utf8Encode(*display_codepoint, buf + dest_i);
        if (!utf8_len.has_value()) continue;
        dest_i += *utf8_len;
    }
    return VisualSlice{dest_i, false};
}

size_t saturatingSub(size_t a, size_t b) {
    return a > b ? a - b : 0;
}

const char *errnoToZigName(int err) {
    switch (err) {
    case ENOENT: return "FileNotFound";
    case EACCES: return "AccessDenied";
    case EISDIR: return "IsDir";
    case ENAMETOOLONG: return "NameTooLong";
    case ENOTDIR: return "NotDir";
    case EEXIST: return "PathAlreadyExists";
    case EROFS: return "ReadOnlyFileSystem";
    case ENOSPC: return "NoSpaceLeft";
    case EBUSY: return "FileBusy";
    case EMFILE: return "ProcessFdQuotaExceeded";
    case ENFILE: return "SystemFdQuotaExceeded";
    case ENODEV: return "NoDevice";
    default: return "Unexpected";
    }
}

struct CorrespondingLines {
    enum class InitStatus { Ok, NotWorthPrintingLines, NotWorthPrintingNote, OpenFailed };
    enum class NextStatus { Ok, End, LinesNotFound, ReadFailed };

    std::array<uint8_t, max_source_line_bytes + 4> line_buf;
    size_t line_len = 0;
    std::array<uint8_t, max_source_line_bytes> visual_line_buf;
    size_t visual_line_len = 0;
    bool truncated = false;
    size_t line_num = 1;
    bool initial_line = true;
    uint8_t last_byte = 0;
    bool at_eof = false;
    source_mapping::SourceMappings::CorrespondingSpan span{};
    std::FILE *file = nullptr;
    code_pages::SupportedCodePage code_page = code_pages::SupportedCodePage::windows1252;
    std::string error_name;

    static InitStatus init(
        const ErrorDetails &err_details,
        std::string_view line_for_comparison,
        source_mapping::SourceMappings::CorrespondingSpan corresponding_span,
        std::string_view corresponding_file,
        CorrespondingLines &out) {
        if (err_details.err == ErrorDetails::Error::string_literal_too_long &&
            err_details.token.line_number != corresponding_span.start_line) {
            return InitStatus::NotWorthPrintingNote;
        }
        if (err_details.err == ErrorDetails::Error::string_literal_too_long) {
            return InitStatus::NotWorthPrintingLines;
        }
        out.span = corresponding_span;
        out.code_page = err_details.code_page;
        out.file = files::open(std::string(corresponding_file).c_str(), "rb");
        if (out.file == nullptr) {
            out.error_name = errnoToZigName(errno);
            return InitStatus::OpenFailed;
        }
        bool read_failed = false;
        out.writeLineFromStreamVerbatim(corresponding_span.start_line, read_failed);
        if (read_failed) {
            out.deinit();
            out.error_name = "ReadFailed";
            return InitStatus::OpenFailed;
        }
        VisualSlice visual = writeSourceSlice(
            out.visual_line_buf.data(), std::string_view(
                reinterpret_cast<const char *>(out.line_buf.data()), out.line_len), err_details.code_page);
        out.visual_line_len = visual.len;
        out.truncated = visual.truncated;
        if (corresponding_span.start_line == corresponding_span.end_line &&
            line_for_comparison == std::string_view(
                reinterpret_cast<const char *>(out.visual_line_buf.data()), out.visual_line_len)) {
            out.deinit();
            return InitStatus::NotWorthPrintingNote;
        }
        return InitStatus::Ok;
    }

    VisualLine currentLine() const {
        return VisualLine{
            std::string_view(reinterpret_cast<const char *>(visual_line_buf.data()), visual_line_len),
            truncated,
        };
    }

    NextStatus next(VisualLine &out) {
        if (initial_line) {
            initial_line = false;
            out = currentLine();
            return NextStatus::Ok;
        }
        if (line_num > span.end_line) return NextStatus::End;
        if (at_eof) return NextStatus::LinesNotFound;
        line_len = 0;
        visual_line_len = 0;
        bool read_failed = false;
        writeLineFromStreamVerbatim(line_num, read_failed);
        if (read_failed) return NextStatus::ReadFailed;
        VisualSlice visual = writeSourceSlice(
            visual_line_buf.data(), std::string_view(
                reinterpret_cast<const char *>(line_buf.data()), line_len), code_page);
        visual_line_len = visual.len;
        out = VisualLine{
            std::string_view(reinterpret_cast<const char *>(visual_line_buf.data()), visual_line_len),
            visual.truncated,
        };
        return NextStatus::Ok;
    }

    void writeLineFromStreamVerbatim(size_t line_num_target, bool &read_failed) {
        read_failed = false;
        while (true) {
            int ch = std::fgetc(file);
            if (ch == EOF) {
                if (std::ferror(file)) read_failed = true;
                break;
            }
            uint8_t byte = static_cast<uint8_t>(ch);
            switch (byte) {
            case '\n':
            case '\r': {
                if (!utils::isLineEndingPair(last_byte, byte)) {
                    bool line_complete = line_num == line_num_target;
                    line_num += 1;
                    if (line_complete) {
                        last_byte = byte;
                        return;
                    }
                } else {
                    last_byte = 0;
                    continue;
                }
                break;
            }
            default: {
                if (line_num == line_num_target && line_len < line_buf.size()) {
                    line_buf[line_len] = byte;
                    line_len += 1;
                }
                break;
            }
            }
            last_byte = byte;
        }
        if (!read_failed) {
            at_eof = true;
            line_num += 1;
        }
    }

    void deinit() {
        if (file != nullptr) {
            std::fclose(file);
            file = nullptr;
        }
    }
};

RenderErrorMessageError mapColorError(utils::Terminal::SetColorError err) {
    switch (err) {
    case utils::Terminal::SetColorError::Ok: return RenderErrorMessageError::Ok;
    case utils::Terminal::SetColorError::Canceled: return RenderErrorMessageError::Canceled;
    case utils::Terminal::SetColorError::Unexpected: return RenderErrorMessageError::Unexpected;
    case utils::Terminal::SetColorError::WriteFailed: return RenderErrorMessageError::WriteFailed;
    }
    return RenderErrorMessageError::Unexpected;
}

struct FileWriter {
    utils::Terminal *t;
    RenderErrorMessageError err = RenderErrorMessageError::Ok;

    void writeAll(std::string_view bytes) {
        if (err != RenderErrorMessageError::Ok) return;
        if (bytes.empty()) return;
        if (std::fwrite(bytes.data(), 1, bytes.size(), t->writer) != bytes.size()) {
            err = RenderErrorMessageError::WriteFailed;
        }
    }

    void writeByte(char byte) {
        writeAll(std::string_view(&byte, 1));
    }

    void printF(const char *format, ...) {
        if (err != RenderErrorMessageError::Ok) return;
        va_list args;
        va_start(args, format);
        va_list args_copy;
        va_copy(args_copy, args);
        int len = std::vsnprintf(nullptr, 0, format, args_copy);
        va_end(args_copy);
        if (len < 0) {
            va_end(args);
            return;
        }
        std::vector<char> buffer(static_cast<size_t>(len) + 1);
        std::vsnprintf(buffer.data(), buffer.size(), format, args);
        va_end(args);
        writeAll(std::string_view(buffer.data(), static_cast<size_t>(len)));
    }

    void setColor(utils::Terminal::Color color) {
        if (err != RenderErrorMessageError::Ok) return;
        err = mapColorError(t->setColor(color));
    }

    void splat(char byte, size_t count) {
        if (err != RenderErrorMessageError::Ok) return;
        if (count == 0) return;
        std::string buffer(count, byte);
        writeAll(buffer);
    }
};

} // namespace

utils::Writer::Error ErrorDetails::ExpectedTypes::writeCommaSeparated(utils::Writer *writer) const {
    const bool values[6] = {
        number,
        number_expression,
        string_literal,
        accelerator_type_or_option,
        control_class,
        literal,
    };
    size_t num_set_bits = 0;
    for (bool value : values) {
        if (value) num_set_bits += 1;
    }
    size_t i = 0;
    for (size_t index = 0; index < 6; index++) {
        if (i == num_set_bits) return utils::Writer::Error::Ok;
        if (values[index]) {
            utils::Writer::Error err = writer->writeAll(strings[index].second);
            if (err != utils::Writer::Error::Ok) return err;
            i += 1;
            if (num_set_bits > 2 && i != num_set_bits) {
                err = writer->writeAll(", ");
                if (err != utils::Writer::Error::Ok) return err;
            } else if (i != num_set_bits) {
                err = writer->writeAll(" ");
                if (err != utils::Writer::Error::Ok) return err;
            }
            if (num_set_bits > 1 && i == num_set_bits - 1) {
                err = writer->writeAll("or ");
                if (err != utils::Writer::Error::Ok) return err;
            }
        }
    }
    return utils::Writer::Error::Ok;
}

ErrorDetails::FileOpenError::FileOpenErrorEnum ErrorDetails::FileOpenError::enumFromError(FileOpenErrorEnum err) {
    return err;
}

ErrorDetails::IconReadError::IconReadErrorEnum ErrorDetails::IconReadError::enumFromError(ico::ReadError err) {
    switch (err) {
    case ico::ReadError::Ok:
        assert(false);
        return IconReadErrorEnum::OutOfMemory;
    case ico::ReadError::OutOfMemory: return IconReadErrorEnum::OutOfMemory;
    case ico::ReadError::InvalidHeader: return IconReadErrorEnum::InvalidHeader;
    case ico::ReadError::InvalidImageType: return IconReadErrorEnum::InvalidImageType;
    case ico::ReadError::ImpossibleDataSize: return IconReadErrorEnum::ImpossibleDataSize;
    case ico::ReadError::UnexpectedEOF: return IconReadErrorEnum::UnexpectedEOF;
    case ico::ReadError::ReadFailed: return IconReadErrorEnum::ReadFailed;
    }
    return IconReadErrorEnum::ReadFailed;
}

ErrorDetails::BitmapReadError::BitmapReadErrorEnum ErrorDetails::BitmapReadError::enumFromError(bmp::ReadError err) {
    switch (err) {
    case bmp::ReadError::Ok:
        assert(false);
        return BitmapReadErrorEnum::ReadFailed;
    case bmp::ReadError::ReadFailed: return BitmapReadErrorEnum::ReadFailed;
    case bmp::ReadError::UnexpectedEOF: return BitmapReadErrorEnum::UnexpectedEOF;
    case bmp::ReadError::InvalidFileHeader: return BitmapReadErrorEnum::InvalidFileHeader;
    case bmp::ReadError::ImpossiblePixelDataOffset: return BitmapReadErrorEnum::ImpossiblePixelDataOffset;
    case bmp::ReadError::UnknownBitmapVersion: return BitmapReadErrorEnum::UnknownBitmapVersion;
    case bmp::ReadError::InvalidBitsPerPixel: return BitmapReadErrorEnum::InvalidBitsPerPixel;
    case bmp::ReadError::TooManyColorsInPalette: return BitmapReadErrorEnum::TooManyColorsInPalette;
    case bmp::ReadError::MissingBitfieldMasks: return BitmapReadErrorEnum::MissingBitfieldMasks;
    }
    return BitmapReadErrorEnum::ReadFailed;
}

ErrorDetails::AcceleratorError::AcceleratorErrorEnum ErrorDetails::AcceleratorError::enumFromError(
    res::ParseAcceleratorKeyStringError err) {
    switch (err) {
    case res::ParseAcceleratorKeyStringError::Ok:
        assert(false);
        return AcceleratorErrorEnum::EmptyAccelerator;
    case res::ParseAcceleratorKeyStringError::OutOfMemory:
        assert(false);
        return AcceleratorErrorEnum::EmptyAccelerator;
    case res::ParseAcceleratorKeyStringError::EmptyAccelerator: return AcceleratorErrorEnum::EmptyAccelerator;
    case res::ParseAcceleratorKeyStringError::AcceleratorTooLong: return AcceleratorErrorEnum::AcceleratorTooLong;
    case res::ParseAcceleratorKeyStringError::InvalidControlCharacter: return AcceleratorErrorEnum::InvalidControlCharacter;
    case res::ParseAcceleratorKeyStringError::ControlCharacterOutOfRange: return AcceleratorErrorEnum::ControlCharacterOutOfRange;
    }
    return AcceleratorErrorEnum::EmptyAccelerator;
}

utils::Writer::Error ErrorDetails::render(
    utils::Writer *writer, std::string_view source,
    const std::vector<std::string_view> &strings) const {
    std::string rendered = renderErrorDetails(*this, source, strings);
    return writer->writeAll(rendered);
}

ErrorDetails::VisualTokenInfo ErrorDetails::visualTokenInfo(
    size_t source_line_start, size_t source_line_end, std::string_view source) const {
    switch (err) {
    case Error::illegal_byte:
    case Error::illegal_byte_outside_string_literals:
    case Error::illegal_codepoint_outside_string_literals:
    case Error::illegal_byte_order_mark:
    case Error::illegal_private_use_character:
        return VisualTokenInfo{
            0,
            cellCount(code_page, source, source_line_start, token.start),
            0,
        };
    default: {
        size_t before_start = std::max(
            source_line_start,
            token_span_start.has_value() ? token_span_start->start : token.start);
        size_t before_len = cellCount(code_page, source, before_start, token.start);
        size_t point_offset = cellCount(code_page, source, source_line_start, token.start);
        size_t after_len;
        size_t end = std::min(
            source_line_end,
            token_span_end.has_value() ? token_span_end->end : token.end);
        if (end <= token.start) {
            after_len = 0;
        } else {
            after_len = cellCount(code_page, source, token.start, end) - 1;
        }
        return VisualTokenInfo{before_len, point_offset, after_len};
    }
    }
}

Diagnostics Diagnostics::init() {
    return Diagnostics{};
}

void Diagnostics::deinit() {
    errors.clear();
    strings.clear();
}

AllocatorError Diagnostics::append(ErrorDetails error_details) {
    errors.push_back(std::move(error_details));
    return AllocatorError::Ok;
}

AllocatorError Diagnostics::putString(std::string_view str, SmallestStringIndexType &out) {
    if (strings.size() >= 0xFFFFFFFFu) {
        return AllocatorError::OutOfMemory;
    }
    out = static_cast<SmallestStringIndexType>(strings.size());
    strings.emplace_back(str);
    return AllocatorError::Ok;
}

CancelableError Diagnostics::renderToStderr(
    utils::Io io, utils::Dir cwd, std::string_view source,
    source_mapping::SourceMappings *source_mappings) {
    utils::Terminal t;
    t.writer = io.stderr_file;
    t.mode = RC_ISATTY(RC_FILENO(io.stderr_file)) ? utils::Terminal::Mode::escape_codes : utils::Terminal::Mode::no_color;
    std::vector<std::string_view> string_views;
    string_views.reserve(strings.size());
    for (const std::string &str : strings) string_views.push_back(str);
    for (const ErrorDetails &err_details : errors) {
        RenderErrorMessageError err = renderErrorMessage(
            io, t, cwd, err_details, source, string_views, source_mappings);
        if (err != RenderErrorMessageError::Ok) return CancelableError::Canceled;
    }
    return CancelableError::Ok;
}

bool Diagnostics::contains(ErrorDetails::Error err) const {
    for (const ErrorDetails &details : errors) {
        if (details.err == err) return true;
    }
    return false;
}

bool Diagnostics::containsAny(const std::vector<ErrorDetails::Error> &errors_) const {
    for (const ErrorDetails &details : errors) {
        for (ErrorDetails::Error err : errors_) {
            if (details.err == err) return true;
        }
    }
    return false;
}

RenderErrorMessageError renderErrorMessage(
    utils::Io io, utils::Terminal t, utils::Dir cwd,
    ErrorDetails err_details, std::string_view source,
    const std::vector<std::string_view> &strings,
    source_mapping::SourceMappings *source_mappings) {
    (void)io;
    (void)cwd;
    if (err_details.type == ErrorDetails::Type::hint) return RenderErrorMessageError::Ok;

    size_t source_line_start = err_details.token.getLineStartForErrorDisplay(source);
    size_t column = err_details.token.calculateColumn(source, 1, source_line_start) + 1;

    std::optional<source_mapping::SourceMappings::CorrespondingSpan> corresponding_span = std::nullopt;
    if (source_mappings != nullptr) {
        corresponding_span = source_mappings->getCorrespondingSpan(err_details.token.line_number);
    }
    std::optional<std::string_view> corresponding_file = std::nullopt;
    if (source_mappings != nullptr && corresponding_span.has_value()) {
        corresponding_file = source_mappings->files.get(corresponding_span->filename_offset);
    }
    size_t err_line = corresponding_span.has_value() ? corresponding_span->start_line : err_details.token.line_number;

    FileWriter writer{&t};
    writer.setColor(utils::Terminal::Color::bold);
    if (corresponding_file.has_value()) {
        writer.writeAll(*corresponding_file);
    } else {
        writer.setColor(utils::Terminal::Color::dim);
        writer.writeAll("<after preprocessor>");
        writer.setColor(utils::Terminal::Color::reset);
        writer.setColor(utils::Terminal::Color::bold);
    }
    writer.printF(":%zu:%zu: ", err_line, column);
    switch (err_details.type) {
    case ErrorDetails::Type::err:
        writer.setColor(utils::Terminal::Color::red);
        writer.writeAll("error: ");
        break;
    case ErrorDetails::Type::warning:
        writer.setColor(utils::Terminal::Color::yellow);
        writer.writeAll("warning: ");
        break;
    case ErrorDetails::Type::note:
        writer.setColor(utils::Terminal::Color::cyan);
        writer.writeAll("note: ");
        break;
    case ErrorDetails::Type::hint:
        assert(false);
        break;
    }
    writer.setColor(utils::Terminal::Color::reset);
    writer.setColor(utils::Terminal::Color::bold);
    writer.writeAll(renderErrorDetails(err_details, source, strings));
    writer.writeByte('\n');
    writer.setColor(utils::Terminal::Color::reset);

    if (!err_details.print_source_line) {
        writer.writeByte('\n');
        return writer.err;
    }

    std::string_view source_line = err_details.token.getLineForErrorDisplay(source, source_line_start);
    ErrorDetails::VisualTokenInfo visual_info =
        err_details.visualTokenInfo(source_line_start, source_line_start + source_line.size(), source);
    ErrorDetails::VisualTokenInfo truncated_visual_info{
        visual_info.point_offset > max_source_line_codepoints && visual_info.before_len > 0
            ? saturatingSub(visual_info.before_len + 1, visual_info.point_offset - max_source_line_codepoints)
            : visual_info.before_len,
        std::min(max_source_line_codepoints + 1, visual_info.point_offset),
        visual_info.point_offset > max_source_line_codepoints
            ? std::min(truncated_str.size() - 3, visual_info.after_len)
            : std::min(max_source_line_codepoints - visual_info.point_offset + (truncated_str.size() - 2), visual_info.after_len),
    };

    std::array<uint8_t, max_source_line_bytes> source_line_for_display_buf;
    VisualSlice source_line_for_display = writeSourceSlice(
        source_line_for_display_buf.data(), source_line, err_details.code_page);

    writer.writeAll(std::string_view(
        reinterpret_cast<const char *>(source_line_for_display_buf.data()), source_line_for_display.len));
    if (source_line_for_display.truncated) {
        writer.setColor(utils::Terminal::Color::dim);
        writer.writeAll(truncated_str);
        writer.setColor(utils::Terminal::Color::reset);
    }
    writer.writeByte('\n');

    writer.setColor(utils::Terminal::Color::green);
    size_t num_spaces = truncated_visual_info.point_offset - truncated_visual_info.before_len;
    writer.splat(' ', num_spaces);
    writer.splat('~', truncated_visual_info.before_len);
    writer.writeByte('^');
    writer.splat('~', truncated_visual_info.after_len);
    writer.writeByte('\n');
    writer.setColor(utils::Terminal::Color::reset);

    if (corresponding_span.has_value() && corresponding_file.has_value()) {
        bool worth_printing_lines = true;
        std::optional<std::string> initial_lines_err = std::nullopt;
        CorrespondingLines corresponding_lines;
        std::optional<CorrespondingLines> lines = std::nullopt;
        CorrespondingLines::InitStatus init_status = CorrespondingLines::init(
            err_details,
            std::string_view(reinterpret_cast<const char *>(source_line_for_display_buf.data()), source_line_for_display.len),
            *corresponding_span,
            *corresponding_file,
            corresponding_lines);
        switch (init_status) {
        case CorrespondingLines::InitStatus::Ok:
            lines.emplace(std::move(corresponding_lines));
            break;
        case CorrespondingLines::InitStatus::NotWorthPrintingLines:
            worth_printing_lines = false;
            break;
        case CorrespondingLines::InitStatus::NotWorthPrintingNote:
            return writer.err;
        case CorrespondingLines::InitStatus::OpenFailed:
            initial_lines_err = corresponding_lines.error_name;
            break;
        }

        writer.setColor(utils::Terminal::Color::bold);
        if (corresponding_file.has_value()) {
            writer.writeAll(*corresponding_file);
        } else {
            writer.setColor(utils::Terminal::Color::dim);
            writer.writeAll("<after preprocessor>");
            writer.setColor(utils::Terminal::Color::reset);
            writer.setColor(utils::Terminal::Color::bold);
        }
        writer.printF(":%zu:%zu: ", err_line, column);
        writer.setColor(utils::Terminal::Color::cyan);
        writer.writeAll("note: ");
        writer.setColor(utils::Terminal::Color::reset);
        writer.setColor(utils::Terminal::Color::bold);
        writer.writeAll("this line originated from line");
        if (corresponding_span->start_line != corresponding_span->end_line) {
            writer.printF("s %zu-%zu", corresponding_span->start_line, corresponding_span->end_line);
        } else {
            writer.printF(" %zu", corresponding_span->start_line);
        }
        writer.writeAll(" of file '");
        writer.writeAll(*corresponding_file);
        writer.writeAll("'\n");
        writer.setColor(utils::Terminal::Color::reset);

        if (!worth_printing_lines) return writer.err;

        std::optional<std::string> write_lines_err = std::nullopt;
        if (initial_lines_err.has_value()) {
            write_lines_err = *initial_lines_err;
        } else {
            while (true) {
                VisualLine display_line{};
                CorrespondingLines::NextStatus next_status = lines->next(display_line);
                if (next_status == CorrespondingLines::NextStatus::End) break;
                if (next_status == CorrespondingLines::NextStatus::LinesNotFound) {
                    write_lines_err = "LinesNotFound";
                    break;
                }
                if (next_status == CorrespondingLines::NextStatus::ReadFailed) {
                    write_lines_err = "ReadFailed";
                    break;
                }
                writer.writeAll(display_line.line);
                if (display_line.truncated) {
                    writer.setColor(utils::Terminal::Color::dim);
                    writer.writeAll(truncated_str);
                    writer.setColor(utils::Terminal::Color::reset);
                }
                writer.writeByte('\n');
            }
        }
        if (write_lines_err.has_value()) {
            writer.setColor(utils::Terminal::Color::red);
            writer.writeAll(" | ");
            writer.setColor(utils::Terminal::Color::reset);
            writer.setColor(utils::Terminal::Color::dim);
            writer.printF("unable to print line(s) from file: %s\n", write_lines_err->c_str());
            writer.setColor(utils::Terminal::Color::reset);
        }
        writer.writeByte('\n');
        if (lines.has_value()) lines->deinit();
        return writer.err;
    }
    return writer.err;
}

} // namespace errors
} // namespace rc
