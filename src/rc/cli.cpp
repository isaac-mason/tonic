#include "rc/cli.h"

#include <cassert>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <io.h>
#define RC_ACCESS _access
#define RC_FILENO _fileno
#define RC_ISATTY _isatty
#else
#include <unistd.h>
#define RC_ACCESS access
#define RC_FILENO fileno
#define RC_ISATTY isatty
#endif

#include "rc/lang.h"
#include "rc/res.h"

namespace rc {
namespace lang {

struct LanguageIdFieldName {
    std::string_view name;
    LanguageId id;
};
extern const LanguageIdFieldName language_id_field_names[];
extern const size_t language_id_field_name_count;

} // namespace lang

namespace cli {

namespace {

/// Reproduces std.ascii.startsWithIgnoreCase.
bool startsWithIgnoreCase(std::string_view haystack, std::string_view needle) {
    if (needle.size() > haystack.size()) return false;
    return utils::asciiEqlIgnoreCase(haystack.substr(0, needle.size()), needle);
}

/// Reproduces std.fs.path.basename (posix).
std::string_view basenameOf(std::string_view path) {
    const size_t root_len = (!path.empty() && path[0] == '/') ? 1 : 0;
    size_t root_end_index = root_len;
    while (root_end_index < path.size() && path[root_end_index] == '/') root_end_index += 1;

    size_t end = path.size();
    while (true) {
        if (end == root_end_index) return std::string_view();
        if (path[end - 1] != '/') break;
        end -= 1;
    }
    size_t start = end;
    while (true) {
        if (start == root_end_index) break;
        if (path[start - 1] == '/') break;
        start -= 1;
    }
    if (start == end) return std::string_view();
    return path.substr(start, end - start);
}

/// Reproduces std.fs.path.dirname (posix).
std::optional<std::string_view> dirnameOf(std::string_view path) {
    const size_t root_len = (!path.empty() && path[0] == '/') ? 1 : 0;
    size_t root_end_index = root_len;
    while (root_end_index < path.size() && path[root_end_index] == '/') root_end_index += 1;

    auto root = [&]() -> std::optional<std::string_view> {
        if (root_end_index == 0) return std::nullopt;
        return path.substr(0, root_len);
    };

    size_t end = path.size();
    while (true) {
        if (end == root_end_index) return std::nullopt;
        if (path[end - 1] != '/') break;
        end -= 1;
    }
    size_t start = end;
    while (true) {
        if (start == root_end_index) break;
        if (path[start - 1] == '/') break;
        start -= 1;
    }
    if (start == end) return std::nullopt;

    size_t prev_end = start;
    while (true) {
        if (prev_end == root_end_index) return root();
        if (path[prev_end - 1] != '/') break;
        prev_end -= 1;
    }
    size_t prev_start = prev_end;
    while (true) {
        if (prev_start == root_end_index) break;
        if (path[prev_start - 1] == '/') break;
        prev_start -= 1;
    }
    if (prev_start == prev_end) return root();
    return path.substr(0, prev_end);
}

/// Reproduces std.fs.path.extension.
std::string_view extensionOf(std::string_view path) {
    const std::string_view filename = basenameOf(path);
    const size_t index = filename.rfind('.');
    if (index == std::string_view::npos) return path.substr(path.size());
    if (index == 0) return path.substr(path.size());
    return filename.substr(index);
}

/// Reproduces std.fs.path.stem.
std::string_view stemOf(std::string_view path) {
    const std::string_view filename = basenameOf(path);
    const size_t index = filename.rfind('.');
    if (index == std::string_view::npos) return filename;
    if (index == 0) return filename;
    return filename.substr(0, index);
}

/// Reproduces std.fs.path.isSep (posix).
bool isSep(char c) {
    return c == '/';
}

/// Reproduces std.fmt.parseUnsigned for u16.
bool parseUnsignedU16(std::string_view buf, uint8_t base, uint16_t &out) {
    if (buf.empty()) return false;
    std::string_view buf_start = buf;
    if (buf_start[0] == '_' || buf_start[buf_start.size() - 1] == '_') return false;

    uint64_t accumulate = 0;
    const uint64_t max = 0xFFFF;
    for (char c : buf_start) {
        if (c == '_') continue;
        std::optional<uint8_t> digit_opt = utils::charToDigit(c, base);
        if (!digit_opt.has_value()) return false;
        uint8_t digit = *digit_opt;
        if (accumulate != 0) {
            if (accumulate > max / base) return false;
            accumulate *= base;
        }
        if (static_cast<uint64_t>(digit) > max - accumulate) return false;
        accumulate += digit;
    }
    out = static_cast<uint16_t>(accumulate);
    return true;
}

/// Reproduces std.meta.stringToEnum for Options.OutputFormat.
std::optional<Options::OutputFormat> stringToOutputFormat(std::string_view str) {
    if (str == "res") return Options::OutputFormat::res;
    if (str == "coff") return Options::OutputFormat::coff;
    if (str == "rcpp") return Options::OutputFormat::rcpp;
    return std::nullopt;
}

/// Reproduces std.meta.stringToEnum for Options.AutoIncludes.
std::optional<Options::AutoIncludes> stringToAutoIncludes(std::string_view str) {
    if (str == "any") return Options::AutoIncludes::any;
    if (str == "msvc") return Options::AutoIncludes::msvc;
    if (str == "gnu") return Options::AutoIncludes::gnu;
    if (str == "none") return Options::AutoIncludes::none;
    return std::nullopt;
}

/// Reproduces std.meta.stringToEnum for Options.InputFormat.
std::optional<Options::InputFormat> stringToInputFormat(std::string_view str) {
    if (str == "rc") return Options::InputFormat::rc;
    if (str == "res") return Options::InputFormat::res;
    if (str == "rcpp") return Options::InputFormat::rcpp;
    return std::nullopt;
}

/// Reproduces std.meta.stringToEnum for Options.DepfileFormat.
std::optional<Options::DepfileFormat> stringToDepfileFormat(std::string_view str) {
    if (str == "json") return Options::DepfileFormat::json;
    return std::nullopt;
}

/// Reproduces std.enums.tagName for Options.InputFormat.
std::string_view inputFormatName(Options::InputFormat format) {
    switch (format) {
    case Options::InputFormat::rc: return "rc";
    case Options::InputFormat::res: return "res";
    case Options::InputFormat::rcpp: return "rcpp";
    }
    return "";
}

/// Reproduces std.enums.tagName for Options.OutputFormat.
std::string_view outputFormatName(Options::OutputFormat format) {
    switch (format) {
    case Options::OutputFormat::res: return "res";
    case Options::OutputFormat::coff: return "coff";
    case Options::OutputFormat::rcpp: return "rcpp";
    }
    return "";
}

/// Reproduces std.enums.tagName for code_pages.SupportedCodePage.
std::string_view supportedCodePageName(code_pages::SupportedCodePage code_page) {
    switch (code_page) {
    case code_pages::SupportedCodePage::windows1252: return "windows1252";
    case code_pages::SupportedCodePage::utf8: return "utf8";
    }
    return "";
}

/// Reproduces std.enums.tagName for code_pages.CodePage.
std::string_view codePageName(code_pages::CodePage code_page) {
    switch (code_page) {
    case code_pages::CodePage::windows1252: return "windows1252";
    case code_pages::CodePage::utf8: return "utf8";
    case code_pages::CodePage::ibm037: return "ibm037";
    case code_pages::CodePage::ibm437: return "ibm437";
    case code_pages::CodePage::ibm500: return "ibm500";
    case code_pages::CodePage::asmo708: return "asmo708";
    case code_pages::CodePage::asmo449plus: return "asmo449plus";
    case code_pages::CodePage::transparent_arabic: return "transparent_arabic";
    case code_pages::CodePage::dos720: return "dos720";
    case code_pages::CodePage::ibm737: return "ibm737";
    case code_pages::CodePage::ibm775: return "ibm775";
    case code_pages::CodePage::ibm850: return "ibm850";
    case code_pages::CodePage::ibm852: return "ibm852";
    case code_pages::CodePage::ibm855: return "ibm855";
    case code_pages::CodePage::ibm857: return "ibm857";
    case code_pages::CodePage::ibm00858: return "ibm00858";
    case code_pages::CodePage::ibm860: return "ibm860";
    case code_pages::CodePage::ibm861: return "ibm861";
    case code_pages::CodePage::dos862: return "dos862";
    case code_pages::CodePage::ibm863: return "ibm863";
    case code_pages::CodePage::ibm864: return "ibm864";
    case code_pages::CodePage::ibm865: return "ibm865";
    case code_pages::CodePage::cp866: return "cp866";
    case code_pages::CodePage::ibm869: return "ibm869";
    case code_pages::CodePage::ibm870: return "ibm870";
    case code_pages::CodePage::windows874: return "windows874";
    case code_pages::CodePage::cp875: return "cp875";
    case code_pages::CodePage::shift_jis: return "shift_jis";
    case code_pages::CodePage::gb2312: return "gb2312";
    case code_pages::CodePage::ks_c_5601_1987: return "ks_c_5601_1987";
    case code_pages::CodePage::big5: return "big5";
    case code_pages::CodePage::ibm1026: return "ibm1026";
    case code_pages::CodePage::ibm01047: return "ibm01047";
    case code_pages::CodePage::ibm01140: return "ibm01140";
    case code_pages::CodePage::ibm01141: return "ibm01141";
    case code_pages::CodePage::ibm01142: return "ibm01142";
    case code_pages::CodePage::ibm01143: return "ibm01143";
    case code_pages::CodePage::ibm01144: return "ibm01144";
    case code_pages::CodePage::ibm01145: return "ibm01145";
    case code_pages::CodePage::ibm01146: return "ibm01146";
    case code_pages::CodePage::ibm01147: return "ibm01147";
    case code_pages::CodePage::ibm01148: return "ibm01148";
    case code_pages::CodePage::ibm01149: return "ibm01149";
    case code_pages::CodePage::utf16: return "utf16";
    case code_pages::CodePage::utf16_fffe: return "utf16_fffe";
    case code_pages::CodePage::windows1250: return "windows1250";
    case code_pages::CodePage::windows1251: return "windows1251";
    case code_pages::CodePage::windows1253: return "windows1253";
    case code_pages::CodePage::windows1254: return "windows1254";
    case code_pages::CodePage::windows1255: return "windows1255";
    case code_pages::CodePage::windows1256: return "windows1256";
    case code_pages::CodePage::windows1257: return "windows1257";
    case code_pages::CodePage::windows1258: return "windows1258";
    case code_pages::CodePage::johab: return "johab";
    case code_pages::CodePage::macintosh: return "macintosh";
    case code_pages::CodePage::x_mac_japanese: return "x_mac_japanese";
    case code_pages::CodePage::x_mac_chinesetrad: return "x_mac_chinesetrad";
    case code_pages::CodePage::x_mac_korean: return "x_mac_korean";
    case code_pages::CodePage::x_mac_arabic: return "x_mac_arabic";
    case code_pages::CodePage::x_mac_hebrew: return "x_mac_hebrew";
    case code_pages::CodePage::x_mac_greek: return "x_mac_greek";
    case code_pages::CodePage::x_mac_cyrillic: return "x_mac_cyrillic";
    case code_pages::CodePage::x_mac_chinesesimp: return "x_mac_chinesesimp";
    case code_pages::CodePage::x_mac_romanian: return "x_mac_romanian";
    case code_pages::CodePage::x_mac_ukranian: return "x_mac_ukranian";
    case code_pages::CodePage::x_mac_thai: return "x_mac_thai";
    case code_pages::CodePage::x_mac_ce: return "x_mac_ce";
    case code_pages::CodePage::x_mac_icelandic: return "x_mac_icelandic";
    case code_pages::CodePage::x_mac_turkish: return "x_mac_turkish";
    case code_pages::CodePage::x_mac_croatian: return "x_mac_croatian";
    case code_pages::CodePage::utf32: return "utf32";
    case code_pages::CodePage::utf32_be: return "utf32_be";
    case code_pages::CodePage::x_chinese_cns: return "x_chinese_cns";
    case code_pages::CodePage::x_cp20001: return "x_cp20001";
    case code_pages::CodePage::x_chinese_eten: return "x_chinese_eten";
    case code_pages::CodePage::x_cp20003: return "x_cp20003";
    case code_pages::CodePage::x_cp20004: return "x_cp20004";
    case code_pages::CodePage::x_cp20005: return "x_cp20005";
    case code_pages::CodePage::x_ia5: return "x_ia5";
    case code_pages::CodePage::x_ia5_german: return "x_ia5_german";
    case code_pages::CodePage::x_ia5_swedish: return "x_ia5_swedish";
    case code_pages::CodePage::x_ia5_norwegian: return "x_ia5_norwegian";
    case code_pages::CodePage::us_ascii: return "us_ascii";
    case code_pages::CodePage::x_cp20261: return "x_cp20261";
    case code_pages::CodePage::x_cp20269: return "x_cp20269";
    case code_pages::CodePage::ibm273: return "ibm273";
    case code_pages::CodePage::ibm277: return "ibm277";
    case code_pages::CodePage::ibm278: return "ibm278";
    case code_pages::CodePage::ibm280: return "ibm280";
    case code_pages::CodePage::ibm284: return "ibm284";
    case code_pages::CodePage::ibm285: return "ibm285";
    case code_pages::CodePage::ibm290: return "ibm290";
    case code_pages::CodePage::ibm297: return "ibm297";
    case code_pages::CodePage::ibm420: return "ibm420";
    case code_pages::CodePage::ibm423: return "ibm423";
    case code_pages::CodePage::ibm424: return "ibm424";
    case code_pages::CodePage::x_ebcdic_korean_extended: return "x_ebcdic_korean_extended";
    case code_pages::CodePage::ibm_thai: return "ibm_thai";
    case code_pages::CodePage::koi8_r: return "koi8_r";
    case code_pages::CodePage::ibm871: return "ibm871";
    case code_pages::CodePage::ibm880: return "ibm880";
    case code_pages::CodePage::ibm905: return "ibm905";
    case code_pages::CodePage::ibm00924: return "ibm00924";
    case code_pages::CodePage::euc_jp_jis: return "euc_jp_jis";
    case code_pages::CodePage::x_cp20936: return "x_cp20936";
    case code_pages::CodePage::x_cp20949: return "x_cp20949";
    case code_pages::CodePage::cp1025: return "cp1025";
    case code_pages::CodePage::koi8_u: return "koi8_u";
    case code_pages::CodePage::iso8859_1: return "iso8859_1";
    case code_pages::CodePage::iso8859_2: return "iso8859_2";
    case code_pages::CodePage::iso8859_3: return "iso8859_3";
    case code_pages::CodePage::iso8859_4: return "iso8859_4";
    case code_pages::CodePage::iso8859_5: return "iso8859_5";
    case code_pages::CodePage::iso8859_6: return "iso8859_6";
    case code_pages::CodePage::iso8859_7: return "iso8859_7";
    case code_pages::CodePage::iso8859_8: return "iso8859_8";
    case code_pages::CodePage::iso8859_9: return "iso8859_9";
    case code_pages::CodePage::iso8859_13: return "iso8859_13";
    case code_pages::CodePage::iso8859_15: return "iso8859_15";
    case code_pages::CodePage::x_europa: return "x_europa";
    case code_pages::CodePage::is8859_8_i: return "is8859_8_i";
    case code_pages::CodePage::iso2022_jp: return "iso2022_jp";
    case code_pages::CodePage::cs_iso2022_jp: return "cs_iso2022_jp";
    case code_pages::CodePage::iso2022_jp_jis_x: return "iso2022_jp_jis_x";
    case code_pages::CodePage::iso2022_kr: return "iso2022_kr";
    case code_pages::CodePage::x_cp50227: return "x_cp50227";
    case code_pages::CodePage::iso2022_chinesetrad: return "iso2022_chinesetrad";
    case code_pages::CodePage::ebcdic_jp_katakana_extended: return "ebcdic_jp_katakana_extended";
    case code_pages::CodePage::ebcdic_us_ca_jp: return "ebcdic_us_ca_jp";
    case code_pages::CodePage::ebcdic_kr_extended: return "ebcdic_kr_extended";
    case code_pages::CodePage::ebcdic_chinesesimp_extended: return "ebcdic_chinesesimp_extended";
    case code_pages::CodePage::ebcdic_chinesesimp: return "ebcdic_chinesesimp";
    case code_pages::CodePage::ebcdic_us_ca_chinesetrad: return "ebcdic_us_ca_chinesetrad";
    case code_pages::CodePage::ebcdic_jp_latin_extended: return "ebcdic_jp_latin_extended";
    case code_pages::CodePage::euc_jp: return "euc_jp";
    case code_pages::CodePage::euc_cn: return "euc_cn";
    case code_pages::CodePage::euc_kr: return "euc_kr";
    case code_pages::CodePage::euc_chinesetrad: return "euc_chinesetrad";
    case code_pages::CodePage::hz_gb2312: return "hz_gb2312";
    case code_pages::CodePage::gb18030: return "gb18030";
    case code_pages::CodePage::x_iscii_de: return "x_iscii_de";
    case code_pages::CodePage::x_iscii_be: return "x_iscii_be";
    case code_pages::CodePage::x_iscii_ta: return "x_iscii_ta";
    case code_pages::CodePage::x_iscii_te: return "x_iscii_te";
    case code_pages::CodePage::x_iscii_as: return "x_iscii_as";
    case code_pages::CodePage::x_iscii_or: return "x_iscii_or";
    case code_pages::CodePage::x_iscii_ka: return "x_iscii_ka";
    case code_pages::CodePage::x_iscii_ma: return "x_iscii_ma";
    case code_pages::CodePage::x_iscii_gu: return "x_iscii_gu";
    case code_pages::CodePage::x_iscii_pa: return "x_iscii_pa";
    case code_pages::CodePage::utf7: return "utf7";
    }
    return "";
}

/// Reproduces std.enums.tagName for std.coff.IMAGE.FILE.MACHINE.
std::string_view coffMachineName(cvtres::CoffMachine machine) {
    switch (machine) {
    case cvtres::CoffMachine::UNKNOWN: return "UNKNOWN";
    case cvtres::CoffMachine::ALPHA: return "ALPHA";
    case cvtres::CoffMachine::ALPHA64: return "ALPHA64";
    case cvtres::CoffMachine::AM33: return "AM33";
    case cvtres::CoffMachine::AMD64: return "AMD64";
    case cvtres::CoffMachine::ARM: return "ARM";
    case cvtres::CoffMachine::ARM64: return "ARM64";
    case cvtres::CoffMachine::ARM64EC: return "ARM64EC";
    case cvtres::CoffMachine::ARM64X: return "ARM64X";
    case cvtres::CoffMachine::ARMNT: return "ARMNT";
    case cvtres::CoffMachine::EBC: return "EBC";
    case cvtres::CoffMachine::I386: return "I386";
    case cvtres::CoffMachine::IA64: return "IA64";
    case cvtres::CoffMachine::LOONGARCH32: return "LOONGARCH32";
    case cvtres::CoffMachine::LOONGARCH64: return "LOONGARCH64";
    case cvtres::CoffMachine::M32R: return "M32R";
    case cvtres::CoffMachine::MIPS16: return "MIPS16";
    case cvtres::CoffMachine::MIPSFPU: return "MIPSFPU";
    case cvtres::CoffMachine::MIPSFPU16: return "MIPSFPU16";
    case cvtres::CoffMachine::POWERPC: return "POWERPC";
    case cvtres::CoffMachine::POWERPCFP: return "POWERPCFP";
    case cvtres::CoffMachine::R3000BE: return "R3000BE";
    case cvtres::CoffMachine::R3000: return "R3000";
    case cvtres::CoffMachine::R4000: return "R4000";
    case cvtres::CoffMachine::R10000: return "R10000";
    case cvtres::CoffMachine::RISCV32: return "RISCV32";
    case cvtres::CoffMachine::RISCV64: return "RISCV64";
    case cvtres::CoffMachine::RISCV128: return "RISCV128";
    case cvtres::CoffMachine::SH3: return "SH3";
    case cvtres::CoffMachine::SH3DSP: return "SH3DSP";
    case cvtres::CoffMachine::SH4: return "SH4";
    case cvtres::CoffMachine::SH5: return "SH5";
    case cvtres::CoffMachine::THUMB: return "THUMB";
    case cvtres::CoffMachine::WCEMIPSV2: return "WCEMIPSV2";
    }
    return "";
}

/// Reproduces std.enums.fromInt + tagName for lang.LanguageId.
std::optional<std::string_view> languageIdName(uint16_t language_id) {
    for (size_t i = 0; i < lang::language_id_field_name_count; i++) {
        if (static_cast<uint16_t>(lang::language_id_field_names[i].id) == language_id) {
            return lang::language_id_field_names[i].name;
        }
    }
    return std::nullopt;
}

std::string decimalString(uint64_t value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(value));
    return std::string(buf);
}

std::string hexString(uint64_t value) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%llx", static_cast<unsigned long long>(value));
    return std::string(buf);
}

struct RenderSink {
    utils::Terminal *t = nullptr;
    utils::Writer *w = nullptr;
    utils::Writer::Error err = utils::Writer::Error::Ok;

    void writeAll(std::string_view bytes) {
        if (err != utils::Writer::Error::Ok) return;
        if (w != nullptr) {
            err = w->writeAll(bytes);
            return;
        }
        if (bytes.empty()) return;
        if (std::fwrite(bytes.data(), 1, bytes.size(), t->writer) != bytes.size()) {
            err = utils::Writer::Error::WriteFailed;
        }
    }

    void writeByte(char byte) {
        writeAll(std::string_view(&byte, 1));
    }

    void setColor(utils::Terminal::Color color) {
        if (err != utils::Writer::Error::Ok) return;
        if (t == nullptr) return;
        if (t->setColor(color) != utils::Terminal::SetColorError::Ok) {
            err = utils::Writer::Error::WriteFailed;
        }
    }

    void splat(char byte, size_t count) {
        if (err != utils::Writer::Error::Ok) return;
        if (count == 0) return;
        std::string buffer(count, byte);
        writeAll(buffer);
    }
};

utils::Writer::Error renderErrorMessageImpl(
    RenderSink &sink, const Diagnostics::ErrorDetails &err_details,
    const std::vector<std::string_view> &args) {
    sink.setColor(utils::Terminal::Color::dim);
    sink.writeAll("<cli>");
    sink.setColor(utils::Terminal::Color::reset);
    sink.setColor(utils::Terminal::Color::bold);
    sink.writeAll(": ");
    switch (err_details.type) {
    case Diagnostics::ErrorDetails::Type::err:
        sink.setColor(utils::Terminal::Color::red);
        sink.writeAll("error: ");
        break;
    case Diagnostics::ErrorDetails::Type::warning:
        sink.setColor(utils::Terminal::Color::yellow);
        sink.writeAll("warning: ");
        break;
    case Diagnostics::ErrorDetails::Type::note:
        sink.setColor(utils::Terminal::Color::cyan);
        sink.writeAll("note: ");
        break;
    }
    sink.setColor(utils::Terminal::Color::reset);
    sink.setColor(utils::Terminal::Color::bold);
    sink.writeAll(err_details.msg);
    sink.writeByte('\n');
    sink.setColor(utils::Terminal::Color::reset);

    if (!err_details.print_args) {
        sink.writeByte('\n');
        return sink.err;
    }

    sink.setColor(utils::Terminal::Color::dim);
    const std::string_view prefix = " ... ";
    sink.writeAll(prefix);
    sink.setColor(utils::Terminal::Color::reset);

    const std::string_view arg_with_name = args[err_details.arg_index];
    const Diagnostics::ErrorDetails::ArgSpan &span = err_details.arg_span;

    const size_t prefix_len = span.prefix_len;
    const std::string_view prefix_slice = prefix_len <= arg_with_name.size()
        ? arg_with_name.substr(0, prefix_len)
        : arg_with_name;
    const std::string_view before_name_slice = span.name_offset <= arg_with_name.size()
        ? arg_with_name.substr(prefix_len, span.name_offset - prefix_len)
        : std::string_view();
    std::string_view name_slice = span.name_offset <= arg_with_name.size()
        ? arg_with_name.substr(span.name_offset)
        : std::string_view();
    if (span.name_len > 0) {
        name_slice = name_slice.substr(0, span.name_len);
    }
    const size_t after_name_start = span.name_offset + name_slice.size();
    const std::string_view after_name_slice = after_name_start <= arg_with_name.size()
        ? arg_with_name.substr(after_name_start)
        : std::string_view();

    sink.writeAll(prefix_slice);
    if (!before_name_slice.empty()) {
        sink.setColor(utils::Terminal::Color::dim);
        sink.writeAll(before_name_slice);
        sink.setColor(utils::Terminal::Color::reset);
    }
    sink.writeAll(name_slice);
    if (!after_name_slice.empty()) {
        sink.setColor(utils::Terminal::Color::dim);
        sink.writeAll(after_name_slice);
        sink.setColor(utils::Terminal::Color::reset);
    }

    size_t next_arg_len = 0;
    if (span.point_at_next_arg && err_details.arg_index + 1 < args.size()) {
        const std::string_view next_arg = args[err_details.arg_index + 1];
        sink.writeByte(' ');
        sink.writeAll(next_arg);
        next_arg_len = next_arg.size();
    }

    const size_t last_shown_arg_index = span.point_at_next_arg
        ? err_details.arg_index + 1
        : err_details.arg_index;
    if (last_shown_arg_index + 1 < args.size()) {
        if (span.value_offset >= arg_with_name.size()) {
            sink.writeByte(' ');
        }
        sink.setColor(utils::Terminal::Color::dim);
        sink.writeAll(" ...");
        sink.setColor(utils::Terminal::Color::reset);
    }
    sink.writeByte('\n');

    sink.setColor(utils::Terminal::Color::green);
    sink.splat(' ', prefix.size());
    if (span.prefix_len == arg_with_name.size()) {
        sink.splat('^', span.prefix_len);
    } else {
        sink.splat('~', span.prefix_len);
        sink.splat(' ', span.name_offset - span.prefix_len);
        if (!span.point_at_next_arg && span.value_offset == 0) {
            sink.writeByte('^');
            sink.splat('~', name_slice.size() - 1);
        } else if (span.value_offset > 0) {
            sink.splat('~', span.value_offset - span.name_offset);
            sink.writeByte('^');
            if (span.value_offset < arg_with_name.size()) {
                sink.splat('~', arg_with_name.size() - span.value_offset - 1);
            }
        } else if (span.point_at_next_arg) {
            sink.splat('~', arg_with_name.size() - span.name_offset + 1);
            sink.writeByte('^');
            if (next_arg_len > 0) {
                sink.splat('~', next_arg_len - 1);
            }
        }
    }
    sink.writeByte('\n');
    sink.setColor(utils::Terminal::Color::reset);
    return sink.err;
}

} // namespace

utils::Writer::Error writeUsage(utils::Writer *writer, std::string_view command_name) {
    utils::Writer::Error err = writer->writeAll("Usage: ");
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeAll(command_name);
    if (err != utils::Writer::Error::Ok) return err;
    return writer->writeAll(usage_string_after_command_name);
}

Diagnostics Diagnostics::init() {
    return Diagnostics{};
}

void Diagnostics::deinit() {
    errors.clear();
}

AllocatorError Diagnostics::append(ErrorDetails error_details) {
    errors.push_back(std::move(error_details));
    return AllocatorError::Ok;
}

CancelableError Diagnostics::renderToStderr(
    utils::Io io, const std::vector<std::string_view> &args) {
    utils::Terminal t;
    t.writer = io.stderr_file;
    t.mode = RC_ISATTY(RC_FILENO(io.stderr_file)) ? utils::Terminal::Mode::escape_codes : utils::Terminal::Mode::no_color;
    (void)renderToTerminal(t, args);
    return CancelableError::Ok;
}

utils::Writer::Error Diagnostics::renderToTerminal(
    utils::Terminal terminal, const std::vector<std::string_view> &args) {
    for (const ErrorDetails &err_details : errors) {
        utils::Writer::Error err = renderErrorMessage(terminal, err_details, args);
        if (err != utils::Writer::Error::Ok) return err;
    }
    return utils::Writer::Error::Ok;
}

utils::Writer::Error Diagnostics::renderToWriter(
    utils::Writer *writer, const std::vector<std::string_view> &args) {
    for (const ErrorDetails &err_details : errors) {
        RenderSink sink;
        sink.w = writer;
        utils::Writer::Error err = renderErrorMessageImpl(sink, err_details, args);
        if (err != utils::Writer::Error::Ok) return err;
    }
    return utils::Writer::Error::Ok;
}

bool Diagnostics::hasError() const {
    for (const ErrorDetails &err : errors) {
        if (err.type == ErrorDetails::Type::err) return true;
    }
    return false;
}

Options::IoSource::~IoSource() {
    if (tag == Tag::filename) {
        filename.~basic_string();
    }
}

Options::SymbolValue::~SymbolValue() {
    if (tag == SymbolAction::define) {
        define.~basic_string();
    }
}

void Options::SymbolValue::deinit() {
    if (tag == SymbolAction::define) {
        define.clear();
    }
}

AllocatorError Options::define(std::string_view identifier, std::string_view value) {
    auto it = symbols.find(std::string(identifier));
    if (it != symbols.end()) {
        if (it->second.tag == SymbolAction::undefine) return AllocatorError::Ok;
        it->second.define = std::string(value);
        return AllocatorError::Ok;
    }
    auto result = symbols.try_emplace(std::string(identifier));
    SymbolValue &symbol_value = result.first->second;
    new (static_cast<void *>(&symbol_value.define)) std::string(value);
    symbol_value.tag = SymbolAction::define;
    return AllocatorError::Ok;
}

AllocatorError Options::undefine(std::string_view identifier) {
    auto it = symbols.find(std::string(identifier));
    if (it != symbols.end()) {
        it->second.deinit();
        if (it->second.tag == SymbolAction::define) {
            it->second.define.~basic_string();
        }
        it->second.tag = SymbolAction::undefine;
        new (static_cast<void *>(&it->second.undefine)) std::monostate();
        return AllocatorError::Ok;
    }
    auto result = symbols.try_emplace(std::string(identifier));
    result.first->second.tag = SymbolAction::undefine;
    return AllocatorError::Ok;
}

AllocatorError Options::maybeAppendRC(utils::Io io, utils::Dir cwd) {
    (void)io;
    (void)cwd;
    if (input_source.tag == IoSource::Tag::stdio) return AllocatorError::Ok;
    if (input_format == InputFormat::rc && extensionOf(input_source.filename).empty()) {
        if (RC_ACCESS(input_source.filename.c_str(), F_OK) != 0) {
            if (errno == ENOENT) {
                input_source.filename += ".rc";
            }
        }
    }
    return AllocatorError::Ok;
}

void Options::deinit() {
    extra_include_paths.clear();
    if (input_source.tag == IoSource::Tag::filename) input_source.filename.clear();
    if (output_source.tag == IoSource::Tag::filename) output_source.filename.clear();
    symbols.clear();
    depfile_path.reset();
    coff_options.define_external_symbol.reset();
}

utils::Writer::Error Options::dumpVerbose(utils::Writer *writer) const {
    const std::string_view input_source_name = input_source.tag == IoSource::Tag::stdio
        ? std::string_view("<stdin>")
        : std::string_view(input_source.filename);
    const std::string_view output_source_name = output_source.tag == IoSource::Tag::stdio
        ? std::string_view("<stdout>")
        : std::string_view(output_source.filename);
    utils::Writer::Error err = writer->writeAll(
        "Input filename: " + std::string(input_source_name) + " (format=" +
        std::string(inputFormatName(input_format)) + ")\n");
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeAll(
        "Output filename: " + std::string(output_source_name) + " (format=" +
        std::string(outputFormatName(output_format)) + ")\n");
    if (err != utils::Writer::Error::Ok) return err;
    if (output_format == OutputFormat::coff) {
        err = writer->writeAll(
            " Target machine type for COFF: " +
            std::string(coffMachineName(coff_options.target)) + "\n");
        if (err != utils::Writer::Error::Ok) return err;
    }

    if (!extra_include_paths.empty()) {
        err = writer->writeAll(" Extra include paths:\n");
        if (err != utils::Writer::Error::Ok) return err;
        for (const std::string &extra_include_path : extra_include_paths) {
            err = writer->writeAll("  \"" + extra_include_path + "\"\n");
            if (err != utils::Writer::Error::Ok) return err;
        }
    }
    if (ignore_include_env_var) {
        err = writer->writeAll(" The INCLUDE environment variable will be ignored\n");
        if (err != utils::Writer::Error::Ok) return err;
    }
    if (preprocess == Preprocess::no) {
        err = writer->writeAll(" The preprocessor will not be invoked\n");
        if (err != utils::Writer::Error::Ok) return err;
    } else if (preprocess == Preprocess::only) {
        err = writer->writeAll(" Only the preprocessor will be invoked\n");
        if (err != utils::Writer::Error::Ok) return err;
    }
    if (!symbols.empty()) {
        err = writer->writeAll(" Symbols:\n");
        if (err != utils::Writer::Error::Ok) return err;
        for (const auto &symbol : symbols) {
            const std::string_view verb = symbol.second.tag == SymbolAction::define
                ? std::string_view("#define")
                : std::string_view("#undef");
            err = writer->writeAll("  " + std::string(verb) + " " + symbol.first);
            if (err != utils::Writer::Error::Ok) return err;
            if (symbol.second.tag == SymbolAction::define) {
                err = writer->writeAll(" " + symbol.second.define);
                if (err != utils::Writer::Error::Ok) return err;
            }
            err = writer->writeAll("\n");
            if (err != utils::Writer::Error::Ok) return err;
        }
    }
    if (null_terminate_string_table_strings) {
        err = writer->writeAll(" Strings in string tables will be null-terminated\n");
        if (err != utils::Writer::Error::Ok) return err;
    }
    if (max_string_literal_codepoints != lex::default_max_string_literal_codepoints) {
        err = writer->writeAll(" Max string literal length: " + decimalString(max_string_literal_codepoints) + "\n");
        if (err != utils::Writer::Error::Ok) return err;
    }
    if (silent_duplicate_control_ids) {
        err = writer->writeAll(" Duplicate control IDs will not emit warnings\n");
        if (err != utils::Writer::Error::Ok) return err;
    }
    if (silent_duplicate_control_ids) {
        err = writer->writeAll(" Invalid code page in .rc will produce a warning (instead of an error)\n");
        if (err != utils::Writer::Error::Ok) return err;
    }

    const uint16_t language_id = default_language_id.value_or(res::Language::default_);
    std::string_view language_name = "<UNKNOWN>";
    if (std::optional<std::string_view> maybe_name = languageIdName(language_id); maybe_name.has_value()) {
        language_name = *maybe_name;
    } else if (language_id == lang::LOCALE_CUSTOM_UNSPECIFIED) {
        language_name = "LOCALE_CUSTOM_UNSPECIFIED";
    }
    err = writer->writeAll(
        "Default language: " + std::string(language_name) + " (id=0x" + hexString(language_id) + ")\n");
    if (err != utils::Writer::Error::Ok) return err;

    const code_pages::SupportedCodePage code_page = default_code_page.value_or(code_pages::SupportedCodePage::windows1252);
    err = writer->writeAll(
        "Default codepage: " + std::string(supportedCodePageName(code_page)) + " (id=" +
        decimalString(static_cast<uint16_t>(code_page)) + ")\n");
    return err;
}

std::string_view extension(Options::OutputFormat format) {
    switch (format) {
    case Options::OutputFormat::rcpp: return ".rcpp";
    case Options::OutputFormat::coff: return ".obj";
    case Options::OutputFormat::res: return ".res";
    }
    return "";
}

bool Arg::fromString(std::string_view str, Arg &out) {
    if (str.size() >= 2 && str[0] == '-' && str[1] == '-') {
        out = Arg{Prefix::long_, 2, str};
        return true;
    } else if (str.size() >= 1 && str[0] == '-') {
        out = Arg{Prefix::short_, 1, str};
        return true;
    } else if (str.size() >= 1 && str[0] == '/') {
        out = Arg{Prefix::slash, 1, str};
        return true;
    }
    return false;
}

std::string_view Arg::prefixSlice() const {
    return full.substr(0, prefix == Prefix::long_ ? 2 : 1);
}

std::string_view Arg::name() const {
    return full.substr(name_offset);
}

std::string_view Arg::optionWithoutPrefix(size_t option_len) const {
    if (option_len == 0) return name();
    return name().substr(0, option_len);
}

Diagnostics::ErrorDetails::ArgSpan Arg::missingSpan() const {
    Diagnostics::ErrorDetails::ArgSpan span;
    span.point_at_next_arg = true;
    span.value_offset = 0;
    span.name_offset = name_offset;
    span.prefix_len = prefixSlice().size();
    return span;
}

Diagnostics::ErrorDetails::ArgSpan Arg::optionAndAfterSpan() const {
    return optionSpan(0);
}

Diagnostics::ErrorDetails::ArgSpan Arg::optionSpan(size_t option_len) const {
    Diagnostics::ErrorDetails::ArgSpan span;
    span.name_offset = name_offset;
    span.prefix_len = prefixSlice().size();
    span.name_len = option_len;
    return span;
}

bool Arg::looksLikeFilepath(utils::Io io) const {
    (void)io;
    const bool meets_min_requirements = prefix == Prefix::slash && isSupportedInputExtension(extensionOf(full));
    if (!meets_min_requirements) return false;

    bool could_be_fo_option = false;
    const std::string_view after_prefix = full.substr(1);
    for (size_t i = 0; i + 2 <= after_prefix.size(); i++) {
        const std::string_view window = after_prefix.substr(i, 2);
        if (utils::asciiEqlIgnoreCase(window, "fo")) {
            could_be_fo_option = true;
            break;
        }
        if (window[0] == '/') break;
    }
    if (!could_be_fo_option) return true;

    std::string path(full);
    if (RC_ACCESS(path.c_str(), F_OK) != 0) return false;
    return true;
}

Diagnostics::ErrorDetails::ArgSpan Arg::Value::argSpan(Arg arg) const {
    Diagnostics::ErrorDetails::ArgSpan span;
    const size_t prefix_len = arg.prefixSlice().size();
    switch (index_increment) {
    case 1:
        span.value_offset = static_cast<size_t>(slice.data() - arg.full.data());
        span.prefix_len = prefix_len;
        span.name_offset = arg.name_offset;
        return span;
    case 2:
        span.point_at_next_arg = true;
        span.prefix_len = prefix_len;
        span.name_offset = arg.name_offset;
        return span;
    default:
        assert(false);
        return span;
    }
}

size_t Arg::Value::index(size_t arg_index) const {
    if (index_increment == 2) return arg_index + 1;
    return arg_index;
}

Arg::ValueError Arg::value(
    size_t option_len, size_t index, const std::vector<std::string_view> &args, Value &out) const {
    const std::string_view rest = full.substr(name_offset + option_len);
    if (!rest.empty()) {
        out.slice = rest;
        out.index_increment = 1;
        return ValueError::Ok;
    }
    if (index + 1 >= args.size()) return ValueError::MissingValue;
    out.slice = args[index + 1];
    out.index_increment = 2;
    return ValueError::Ok;
}

ParseError parse(
    utils::Io io, const std::vector<std::string_view> &args,
    Diagnostics *diagnostics, Options &out) {
    Options &options = out;

    std::optional<std::string_view> output_filename = std::nullopt;
    enum class OutputFilenameContextKind { unspecified, positional, arg };
    OutputFilenameContextKind output_filename_context_kind = OutputFilenameContextKind::unspecified;
    size_t output_filename_positional = 0;
    Arg::Context output_filename_context{};
    std::optional<Options::OutputFormat> output_format = std::nullopt;
    Arg::Context output_format_context{};
    std::optional<Options::InputFormat> input_format = std::nullopt;
    Arg::Context input_format_context{};
    size_t input_filename_arg_i = 0;
    Arg::Context preprocess_only_context{};
    Arg::Context depfile_context{};

    size_t arg_i = 0;
    while (arg_i < args.size()) {
        Arg arg;
        if (!Arg::fromString(args[arg_i], arg)) break;
        if (arg.name().empty()) {
            switch (arg.prefix) {
            case Arg::Prefix::long_:
                arg_i += 1;
                goto after_arg_loop;
            default: {
                Diagnostics::ErrorDetails err_details;
                err_details.arg_index = arg_i;
                err_details.arg_span = arg.optionAndAfterSpan();
                err_details.msg = "invalid option: " + std::string(arg.prefixSlice());
                (void)diagnostics->append(std::move(err_details));
                arg_i += 1;
                continue;
            }
            }
        }

        const size_t args_remaining = args.size() - arg_i;
        if (args_remaining <= 2 && arg.looksLikeFilepath(io)) {
            Diagnostics::ErrorDetails err_details;
            err_details.type = Diagnostics::ErrorDetails::Type::note;
            err_details.print_args = true;
            err_details.arg_index = arg_i;
            err_details.msg = "this argument was inferred to be a filepath, so argument parsing was terminated";
            (void)diagnostics->append(std::move(err_details));
            break;
        }

        bool continue_outer = false;
        bool done_outer = false;
        while (!arg.name().empty()) {
            const std::string_view arg_name = arg.name();
            if (startsWithIgnoreCase(arg_name, ":no-preprocess")) {
                options.preprocess = Options::Preprocess::no;
                arg.name_offset += std::string_view(":no-preprocess").size();
            } else if (startsWithIgnoreCase(arg_name, ":output-format")) {
                Arg::Value value;
                if (arg.value(std::string_view(":output-format").size(), arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing value after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(std::string_view(":output-format").size())) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                std::optional<Options::OutputFormat> parsed = stringToOutputFormat(value.slice);
                if (parsed.has_value()) {
                    output_format = parsed;
                } else {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "invalid output format setting: " + std::string(value.slice) + " ";
                    (void)diagnostics->append(std::move(err_details));
                }
                output_format_context = Arg::Context{arg_i, std::string_view(":output-format").size(), arg, value};
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, ":auto-includes")) {
                Arg::Value value;
                if (arg.value(std::string_view(":auto-includes").size(), arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing value after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(std::string_view(":auto-includes").size())) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                std::optional<Options::AutoIncludes> parsed = stringToAutoIncludes(value.slice);
                if (parsed.has_value()) {
                    options.auto_includes = *parsed;
                } else {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "invalid auto includes setting: " + std::string(value.slice) + " ";
                    (void)diagnostics->append(std::move(err_details));
                }
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, ":input-format")) {
                Arg::Value value;
                if (arg.value(std::string_view(":input-format").size(), arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing value after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(std::string_view(":input-format").size())) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                std::optional<Options::InputFormat> parsed = stringToInputFormat(value.slice);
                if (parsed.has_value()) {
                    input_format = parsed;
                } else {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "invalid input format setting: " + std::string(value.slice) + " ";
                    (void)diagnostics->append(std::move(err_details));
                }
                input_format_context = Arg::Context{arg_i, std::string_view(":input-format").size(), arg, value};
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, ":depfile-fmt")) {
                Arg::Value value;
                if (arg.value(std::string_view(":depfile-fmt").size(), arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing value after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(std::string_view(":depfile-fmt").size())) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                std::optional<Options::DepfileFormat> parsed = stringToDepfileFormat(value.slice);
                if (parsed.has_value()) {
                    options.depfile_fmt = *parsed;
                } else {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "invalid depfile format setting: " + std::string(value.slice) + " ";
                    (void)diagnostics->append(std::move(err_details));
                }
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, ":depfile")) {
                Arg::Value value;
                if (arg.value(std::string_view(":depfile").size(), arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing value after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(std::string_view(":depfile").size())) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                options.depfile_path.reset();
                options.depfile_path = std::string(value.slice);
                depfile_context = Arg::Context{arg_i, std::string_view(":depfile").size(), arg, value};
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, ":target")) {
                Arg::Value value;
                if (arg.value(std::string_view(":target").size(), arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing value after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(std::string_view(":target").size())) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                const size_t dash = value.slice.find('-');
                const std::string_view arch_str = dash == std::string_view::npos ? value.slice : value.slice.substr(0, dash);
                std::optional<cvtres::supported_targets::Arch> arch = cvtres::fromStringIgnoreCase(arch_str);
                if (!arch.has_value()) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "invalid or unsupported target architecture: " + std::string(arch_str);
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += value.index_increment;
                    continue_outer = true;
                    break;
                }
                options.coff_options.target = cvtres::toCoffMachineType(*arch);
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "nologo")) {
                arg.name_offset += std::string_view("nologo").size();
            } else if (startsWithIgnoreCase(arg_name, ":debug")) {
                options.debug = true;
                arg.name_offset += std::string_view(":debug").size();
            } else if (startsWithIgnoreCase(arg_name, "tp:")) {
                const std::string_view rest = arg.full.substr(arg.name_offset + 3);
                if (rest.empty()) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    Diagnostics::ErrorDetails::ArgSpan span;
                    span.name_offset = arg.name_offset;
                    span.prefix_len = arg.prefixSlice().size();
                    span.value_offset = arg.name_offset + 3;
                    err_details.arg_span = span;
                    err_details.msg = "missing value for " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(3)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                }
                Diagnostics::ErrorDetails err_details;
                err_details.type = Diagnostics::ErrorDetails::Type::err;
                err_details.arg_index = arg_i;
                err_details.arg_span = arg.optionAndAfterSpan();
                err_details.msg = "the " + std::string(arg.prefixSlice()) +
                    std::string(arg.optionWithoutPrefix(3)) + " option is unsupported";
                (void)diagnostics->append(std::move(err_details));
                arg_i += 1;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "tn")) {
                Arg::Value value;
                if (arg.value(2, arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing value after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(2)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    const size_t value_start = arg.name_offset + 2;
                    value = Arg::Value{arg.full.substr(value_start, 0), 1};
                }
                Diagnostics::ErrorDetails err_details;
                err_details.type = Diagnostics::ErrorDetails::Type::err;
                err_details.arg_index = arg_i;
                err_details.arg_span = arg.optionAndAfterSpan();
                err_details.msg = "the " + std::string(arg.prefixSlice()) +
                    std::string(arg.optionWithoutPrefix(2)) + " option is unsupported";
                (void)diagnostics->append(std::move(err_details));
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "fm") ||
                startsWithIgnoreCase(arg_name, "gn") ||
                startsWithIgnoreCase(arg_name, "g2")) {
                Arg::Value value;
                if (arg.value(2, arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing value after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(2)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    const size_t value_start = arg.name_offset + 2;
                    value = Arg::Value{arg.full.substr(value_start, 0), 1};
                }
                Diagnostics::ErrorDetails err_details;
                err_details.type = Diagnostics::ErrorDetails::Type::err;
                err_details.arg_index = arg_i;
                err_details.arg_span = arg.optionAndAfterSpan();
                err_details.msg = "the " + std::string(arg.prefixSlice()) +
                    std::string(arg.optionWithoutPrefix(2)) + " option is unsupported";
                (void)diagnostics->append(std::move(err_details));
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "g1")) {
                Diagnostics::ErrorDetails err_details;
                err_details.type = Diagnostics::ErrorDetails::Type::err;
                err_details.arg_index = arg_i;
                err_details.arg_span = arg.optionSpan(2);
                err_details.msg = "the " + std::string(arg.prefixSlice()) +
                    std::string(arg.optionWithoutPrefix(2)) + " option is unsupported";
                (void)diagnostics->append(std::move(err_details));
                arg.name_offset += 2;
            } else if (startsWithIgnoreCase(arg_name, "tm") ||
                startsWithIgnoreCase(arg_name, "tc") ||
                startsWithIgnoreCase(arg_name, "tw") ||
                startsWithIgnoreCase(arg_name, "te") ||
                startsWithIgnoreCase(arg_name, "ti") ||
                startsWithIgnoreCase(arg_name, "ta")) {
                Diagnostics::ErrorDetails err_details;
                err_details.type = Diagnostics::ErrorDetails::Type::err;
                err_details.arg_index = arg_i;
                err_details.arg_span = arg.optionSpan(2);
                err_details.msg = "the " + std::string(arg.prefixSlice()) +
                    std::string(arg.optionWithoutPrefix(2)) + " option is unsupported";
                (void)diagnostics->append(std::move(err_details));
                arg.name_offset += 2;
            } else if (startsWithIgnoreCase(arg_name, "fo")) {
                Arg::Value value;
                if (arg.value(2, arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing output path after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(2)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                output_filename_context = Arg::Context{arg_i, 2, arg, value};
                output_filename_context_kind = OutputFilenameContextKind::arg;
                output_filename = value.slice;
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "sl")) {
                Arg::Value value;
                if (arg.value(2, arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing language tag after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(2)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                const std::string_view percent_str = value.slice;
                uint32_t percent = 0;
                if (parsePercent(percent_str, percent) != ParsePercentError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "invalid percent format '" + std::string(percent_str) + "'";
                    (void)diagnostics->append(std::move(err_details));
                    Diagnostics::ErrorDetails note_details;
                    note_details.type = Diagnostics::ErrorDetails::Type::note;
                    note_details.print_args = false;
                    note_details.arg_index = arg_i;
                    note_details.msg = "string length percent must be an integer between 1 and 100 (inclusive)";
                    (void)diagnostics->append(std::move(note_details));
                    arg_i += value.index_increment;
                    continue_outer = true;
                    break;
                }
                if (percent == 0 || percent > 100) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "percent out of range: " + decimalString(percent) +
                        " (parsed from '" + std::string(percent_str) + "')";
                    (void)diagnostics->append(std::move(err_details));
                    Diagnostics::ErrorDetails note_details;
                    note_details.type = Diagnostics::ErrorDetails::Type::note;
                    note_details.print_args = false;
                    note_details.arg_index = arg_i;
                    note_details.msg = "string length percent must be an integer between 1 and 100 (inclusive)";
                    (void)diagnostics->append(std::move(note_details));
                    arg_i += value.index_increment;
                    continue_outer = true;
                    break;
                }
                const float percent_float = static_cast<float>(percent) / 100.0f;
                options.max_string_literal_codepoints = static_cast<uint16_t>(
                    static_cast<float>(percent_float * static_cast<float>(max_string_literal_length_100_percent)));
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "ln")) {
                Arg::Value value;
                if (arg.value(2, arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing language tag after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(2)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                const std::string_view tag = value.slice;
                uint16_t language_id = 0;
                if (lang::tagToInt(tag, language_id) != lang::TagToIntError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "invalid language tag: " + std::string(tag);
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += value.index_increment;
                    continue_outer = true;
                    break;
                }
                options.default_language_id = language_id;
                if (options.default_language_id.value() == lang::LOCALE_CUSTOM_UNSPECIFIED) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.type = Diagnostics::ErrorDetails::Type::warning;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "language tag '" + std::string(tag) +
                        "' does not have an assigned ID so it will be resolved to LOCALE_CUSTOM_UNSPECIFIED (id=0x" +
                        hexString(lang::LOCALE_CUSTOM_UNSPECIFIED) + ")";
                    (void)diagnostics->append(std::move(err_details));
                }
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "l")) {
                Arg::Value value;
                if (arg.value(1, arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing language ID after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(1)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                const std::string_view num_str = value.slice;
                uint16_t language_id = 0;
                if (lang::parseInt(num_str, language_id) != lang::ParseIntError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "invalid language ID: " + std::string(num_str);
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += value.index_increment;
                    continue_outer = true;
                    break;
                }
                options.default_language_id = language_id;
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "h") ||
                (!arg_name.empty() && arg_name[0] == '?')) {
                options.print_help_and_exit = true;
                if (diagnostics->hasError()) {
                    options.deinit();
                    return ParseError::ParseError;
                }
                return ParseError::Ok;
            } else if (startsWithIgnoreCase(arg_name, "q") ||
                startsWithIgnoreCase(arg_name, "g")) {
                Arg::Value value;
                if (arg.value(1, arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing value after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(1)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    const size_t value_start = arg.name_offset + 1;
                    value = Arg::Value{arg.full.substr(value_start, 0), 1};
                }
                Diagnostics::ErrorDetails err_details;
                err_details.type = Diagnostics::ErrorDetails::Type::err;
                err_details.arg_index = arg_i;
                err_details.arg_span = arg.optionAndAfterSpan();
                err_details.msg = "the " + std::string(arg.prefixSlice()) +
                    std::string(arg.optionWithoutPrefix(1)) + " option is unsupported";
                (void)diagnostics->append(std::move(err_details));
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "z") ||
                startsWithIgnoreCase(arg_name, "s")) {
                Arg::Value value;
                if (arg.value(1, arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing value after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(1)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    const size_t value_start = arg.name_offset + 1;
                    value = Arg::Value{arg.full.substr(value_start, 0), 1};
                }
                Diagnostics::ErrorDetails err_details;
                err_details.type = Diagnostics::ErrorDetails::Type::err;
                err_details.arg_index = arg_i;
                err_details.arg_span = arg.optionAndAfterSpan();
                err_details.msg = "the " + std::string(arg.prefixSlice()) +
                    std::string(arg.optionWithoutPrefix(1)) + " option is unsupported";
                (void)diagnostics->append(std::move(err_details));
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "t")) {
                Diagnostics::ErrorDetails err_details;
                err_details.type = Diagnostics::ErrorDetails::Type::err;
                err_details.arg_index = arg_i;
                err_details.arg_span = arg.optionSpan(1);
                err_details.msg = "the " + std::string(arg.prefixSlice()) +
                    std::string(arg.optionWithoutPrefix(1)) + " option is unsupported";
                (void)diagnostics->append(std::move(err_details));
                arg.name_offset += 1;
            } else if (startsWithIgnoreCase(arg_name, "c")) {
                Arg::Value value;
                if (arg.value(1, arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing code page ID after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(1)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                const std::string_view num_str = value.slice;
                uint16_t code_page_id = 0;
                if (!parseUnsignedU16(num_str, 10, code_page_id)) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "invalid code page ID: " + std::string(num_str);
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += value.index_increment;
                    continue_outer = true;
                    break;
                }
                code_pages::SupportedCodePage supported_code_page{};
                code_pages::GetByIdentifierEnsureSupportedError err =
                    code_pages::getByIdentifierEnsureSupported(code_page_id, supported_code_page);
                if (err == code_pages::GetByIdentifierEnsureSupportedError::InvalidCodePage) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "invalid or unknown code page ID: " + decimalString(code_page_id);
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += value.index_increment;
                    continue_outer = true;
                    break;
                } else if (err == code_pages::GetByIdentifierEnsureSupportedError::UnsupportedCodePage) {
                    code_pages::CodePage code_page{};
                    code_pages::GetByIdentifierError get_err = code_pages::getByIdentifier(code_page_id, code_page);
                    assert(get_err == code_pages::GetByIdentifierError::Ok);
                    (void)get_err;
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "unsupported code page: " + std::string(codePageName(code_page)) +
                        " (id=" + decimalString(code_page_id) + ")";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += value.index_increment;
                    continue_outer = true;
                    break;
                }
                options.default_code_page = supported_code_page;
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "v")) {
                options.verbose = true;
                arg.name_offset += 1;
            } else if (startsWithIgnoreCase(arg_name, "x")) {
                options.ignore_include_env_var = true;
                arg.name_offset += 1;
            } else if (startsWithIgnoreCase(arg_name, "p")) {
                options.preprocess = Options::Preprocess::only;
                preprocess_only_context = Arg::Context{arg_i, 1, arg, Arg::Value{}};
                arg.name_offset += 1;
            } else if (startsWithIgnoreCase(arg_name, "i")) {
                Arg::Value value;
                if (arg.value(1, arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing include path after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(1)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                options.extra_include_paths.emplace_back(value.slice);
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "r")) {
                arg.name_offset += 1;
            } else if (startsWithIgnoreCase(arg_name, "n")) {
                options.null_terminate_string_table_strings = true;
                arg.name_offset += 1;
            } else if (startsWithIgnoreCase(arg_name, "y")) {
                options.silent_duplicate_control_ids = true;
                arg.name_offset += 1;
            } else if (startsWithIgnoreCase(arg_name, "w")) {
                options.warn_instead_of_error_on_invalid_code_page = true;
                arg.name_offset += 1;
            } else if (startsWithIgnoreCase(arg_name, "a")) {
                Diagnostics::ErrorDetails err_details;
                err_details.type = Diagnostics::ErrorDetails::Type::warning;
                err_details.arg_index = arg_i;
                err_details.arg_span = arg.optionSpan(1);
                err_details.msg = "option " + std::string(arg.prefixSlice()) +
                    std::string(arg.optionWithoutPrefix(1)) +
                    " has no effect (it is undocumented and its function is unknown in the Win32 RC compiler)";
                (void)diagnostics->append(std::move(err_details));
                arg.name_offset += 1;
            } else if (startsWithIgnoreCase(arg_name, "d")) {
                Arg::Value value;
                if (arg.value(1, arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing symbol to define after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(1)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                utils::TokenizeAny tokenizer = utils::tokenizeAny(value.slice, "=");
                std::optional<std::string_view> maybe_symbol = tokenizer.next();
                std::string_view symbol = *maybe_symbol;
                std::optional<std::string_view> maybe_symbol_value = tokenizer.next();
                std::string_view symbol_value = maybe_symbol_value.has_value() ? *maybe_symbol_value : std::string_view("1");
                if (isValidIdentifier(symbol)) {
                    if (options.define(symbol, symbol_value) != AllocatorError::Ok) {
                        options.deinit();
                        return ParseError::OutOfMemory;
                    }
                } else {
                    Diagnostics::ErrorDetails err_details;
                    err_details.type = Diagnostics::ErrorDetails::Type::warning;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "symbol \"" + std::string(symbol) +
                        "\" is not a valid identifier and therefore cannot be defined";
                    (void)diagnostics->append(std::move(err_details));
                }
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else if (startsWithIgnoreCase(arg_name, "u")) {
                Arg::Value value;
                if (arg.value(1, arg_i, args, value) != Arg::ValueError::Ok) {
                    Diagnostics::ErrorDetails err_details;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = arg.missingSpan();
                    err_details.msg = "missing symbol to undefine after " + std::string(arg.prefixSlice()) +
                        std::string(arg.optionWithoutPrefix(1)) + " option";
                    (void)diagnostics->append(std::move(err_details));
                    arg_i += 1;
                    done_outer = true;
                    break;
                }
                const std::string_view symbol = value.slice;
                if (isValidIdentifier(symbol)) {
                    if (options.undefine(symbol) != AllocatorError::Ok) {
                        options.deinit();
                        return ParseError::OutOfMemory;
                    }
                } else {
                    Diagnostics::ErrorDetails err_details;
                    err_details.type = Diagnostics::ErrorDetails::Type::warning;
                    err_details.arg_index = arg_i;
                    err_details.arg_span = value.argSpan(arg);
                    err_details.msg = "symbol \"" + std::string(symbol) +
                        "\" is not a valid identifier and therefore cannot be undefined";
                    (void)diagnostics->append(std::move(err_details));
                }
                arg_i += value.index_increment;
                continue_outer = true;
                break;
            } else {
                Diagnostics::ErrorDetails err_details;
                err_details.arg_index = arg_i;
                err_details.arg_span = arg.optionAndAfterSpan();
                err_details.msg = "invalid option: " + std::string(arg.prefixSlice()) + std::string(arg.name());
                (void)diagnostics->append(std::move(err_details));
                arg_i += 1;
                continue_outer = true;
                break;
            }
        }
        if (done_outer) break;
        if (continue_outer) continue;
        arg_i += 1;
        continue;
    }
after_arg_loop:

    const size_t num_positionals = args.size() - arg_i;

    if (num_positionals == 0) {
        Diagnostics::ErrorDetails err_details;
        err_details.print_args = false;
        err_details.arg_index = arg_i;
        err_details.msg = "missing input filename";
        (void)diagnostics->append(std::move(err_details));

        if (!args.empty()) {
            const std::string_view last_arg = args[args.size() - 1];
            if (arg_i > 0 && !last_arg.empty() && last_arg[0] == '/' &&
                isSupportedInputExtension(extensionOf(last_arg))) {
                Diagnostics::ErrorDetails note_details;
                note_details.type = Diagnostics::ErrorDetails::Type::note;
                note_details.print_args = true;
                note_details.arg_index = arg_i - 1;
                note_details.msg = "if this argument was intended to be the input filename, adding -- in front of it will exclude it from option parsing";
                (void)diagnostics->append(std::move(note_details));
            }
        }

        options.deinit();
        return ParseError::ParseError;
    }
    options.input_source.tag = Options::IoSource::Tag::filename;
    options.input_source.filename = std::string(args[arg_i]);
    input_filename_arg_i = arg_i;

    enum class InputFormatSource { inferred_from_input_filename, input_format_arg };
    InputFormatSource input_format_source = InputFormatSource::input_format_arg;
    if (!input_format.has_value()) {
        const std::string_view ext = extensionOf(options.input_source.filename);
        if (utils::asciiEqlIgnoreCase(ext, ".res")) {
            input_format = Options::InputFormat::res;
        } else if (utils::asciiEqlIgnoreCase(ext, ".rcpp")) {
            input_format = Options::InputFormat::rcpp;
        } else {
            input_format = Options::InputFormat::rc;
        }
        input_format_source = InputFormatSource::inferred_from_input_filename;
    } else {
        input_format_source = InputFormatSource::input_format_arg;
    }

    if (num_positionals > 1) {
        if (output_filename.has_value()) {
            Diagnostics::ErrorDetails err_details;
            err_details.arg_index = arg_i + 1;
            err_details.msg = "output filename already specified";
            (void)diagnostics->append(std::move(err_details));
            Diagnostics::ErrorDetails note_details;
            note_details.type = Diagnostics::ErrorDetails::Type::note;
            note_details.arg_index = output_filename_context.index;
            note_details.arg_span = output_filename_context.value.argSpan(output_filename_context.arg);
            note_details.msg = "output filename previously specified here";
            (void)diagnostics->append(std::move(note_details));
        } else {
            output_filename = args[arg_i + 1];
            output_filename_context_kind = OutputFilenameContextKind::positional;
            output_filename_positional = arg_i + 1;
        }
    }

    enum class OutputFormatSource {
        inferred_from_input_filename,
        inferred_from_output_filename,
        output_format_arg,
        unable_to_infer_from_input_filename,
        unable_to_infer_from_output_filename,
        inferred_from_preprocess_only,
    };
    OutputFormatSource output_format_source = OutputFormatSource::output_format_arg;
    if (!output_filename.has_value()) {
        if (!output_format.has_value()) {
            output_format_source = OutputFormatSource::inferred_from_input_filename;
            const std::string_view input_ext = extensionOf(options.input_source.filename);
            if (utils::asciiEqlIgnoreCase(input_ext, ".res")) {
                output_format = Options::OutputFormat::coff;
            } else if (options.preprocess == Options::Preprocess::only &&
                (input_format.value() == Options::InputFormat::rc || utils::asciiEqlIgnoreCase(input_ext, ".rc"))) {
                output_format = Options::OutputFormat::rcpp;
                output_format_source = OutputFormatSource::inferred_from_preprocess_only;
            } else {
                if (!utils::asciiEqlIgnoreCase(input_ext, ".res")) {
                    output_format_source = OutputFormatSource::unable_to_infer_from_input_filename;
                }
                output_format = Options::OutputFormat::res;
            }
        } else {
            output_format_source = OutputFormatSource::output_format_arg;
        }
        std::string output_path;
        if (filepathWithExtension(
                options.input_source.filename,
                extension(output_format.value()),
                output_path) != AllocatorError::Ok) {
            options.deinit();
            return ParseError::OutOfMemory;
        }
        options.output_source.tag = Options::IoSource::Tag::filename;
        options.output_source.filename = std::move(output_path);
    } else {
        options.output_source.tag = Options::IoSource::Tag::filename;
        options.output_source.filename = std::string(output_filename.value());
        if (!output_format.has_value()) {
            output_format_source = OutputFormatSource::inferred_from_output_filename;
            const std::string_view ext = extensionOf(options.output_source.filename);
            if (utils::asciiEqlIgnoreCase(ext, ".obj") || utils::asciiEqlIgnoreCase(ext, ".o")) {
                output_format = Options::OutputFormat::coff;
            } else if (utils::asciiEqlIgnoreCase(ext, ".rcpp")) {
                output_format = Options::OutputFormat::rcpp;
            } else {
                if (!utils::asciiEqlIgnoreCase(ext, ".res")) {
                    output_format_source = OutputFormatSource::unable_to_infer_from_output_filename;
                }
                output_format = Options::OutputFormat::res;
            }
        } else {
            output_format_source = OutputFormatSource::output_format_arg;
        }
    }

    options.input_format = input_format.value();
    options.output_format = output_format.value();

    bool print_input_format_source_note = false;
    bool print_output_format_source_note = false;
    if (options.depfile_path.has_value() &&
        (options.input_format == Options::InputFormat::res || options.output_format == Options::OutputFormat::rcpp)) {
        Diagnostics::ErrorDetails err_details;
        err_details.type = Diagnostics::ErrorDetails::Type::warning;
        err_details.arg_index = depfile_context.index;
        err_details.arg_span = depfile_context.value.argSpan(depfile_context.arg);
        if (options.input_format == Options::InputFormat::res) {
            err_details.msg = "the " + std::string(depfile_context.arg.prefixSlice()) +
                std::string(depfile_context.arg.optionWithoutPrefix(depfile_context.option_len)) +
                " option was ignored because the input format is '" +
                std::string(inputFormatName(options.input_format)) + "'";
            print_input_format_source_note = true;
        } else if (options.output_format == Options::OutputFormat::rcpp) {
            err_details.msg = "the " + std::string(depfile_context.arg.prefixSlice()) +
                std::string(depfile_context.arg.optionWithoutPrefix(depfile_context.option_len)) +
                " option was ignored because the output format is '" +
                std::string(outputFormatName(options.output_format)) + "'";
            print_output_format_source_note = true;
        }
        (void)diagnostics->append(std::move(err_details));
    }
    if (!isSupportedTransformation(options.input_format, options.output_format)) {
        Diagnostics::ErrorDetails err_details;
        err_details.arg_index = input_filename_arg_i;
        err_details.print_args = false;
        err_details.msg = "input format '" + std::string(inputFormatName(options.input_format)) +
            "' cannot be converted to output format '" + std::string(outputFormatName(options.output_format)) + "'";
        (void)diagnostics->append(std::move(err_details));
        print_input_format_source_note = true;
        print_output_format_source_note = true;
    }
    if (options.preprocess == Options::Preprocess::only && options.output_format != Options::OutputFormat::rcpp) {
        Diagnostics::ErrorDetails err_details;
        err_details.arg_index = preprocess_only_context.index;
        err_details.msg = "the " + std::string(preprocess_only_context.arg.prefixSlice()) +
            std::string(preprocess_only_context.arg.optionWithoutPrefix(preprocess_only_context.option_len)) +
            " option cannot be used with output format '" +
            std::string(outputFormatName(options.output_format)) + "'";
        (void)diagnostics->append(std::move(err_details));
        print_output_format_source_note = true;
    }
    if (print_input_format_source_note) {
        switch (input_format_source) {
        case InputFormatSource::inferred_from_input_filename: {
            Diagnostics::ErrorDetails err_details;
            err_details.type = Diagnostics::ErrorDetails::Type::note;
            err_details.arg_index = input_filename_arg_i;
            err_details.msg = "the input format was inferred from the input filename";
            (void)diagnostics->append(std::move(err_details));
            break;
        }
        case InputFormatSource::input_format_arg: {
            Diagnostics::ErrorDetails err_details;
            err_details.type = Diagnostics::ErrorDetails::Type::note;
            err_details.arg_index = input_format_context.index;
            err_details.arg_span = input_format_context.value.argSpan(input_format_context.arg);
            err_details.msg = "the input format was specified here";
            (void)diagnostics->append(std::move(err_details));
            break;
        }
        }
    }
    if (print_output_format_source_note) {
        switch (output_format_source) {
        case OutputFormatSource::inferred_from_input_filename:
        case OutputFormatSource::unable_to_infer_from_input_filename: {
            Diagnostics::ErrorDetails err_details;
            err_details.type = Diagnostics::ErrorDetails::Type::note;
            err_details.arg_index = input_filename_arg_i;
            if (output_format_source == OutputFormatSource::inferred_from_input_filename) {
                err_details.msg = "the output format was inferred from the input filename";
            } else {
                err_details.msg = "the output format was unable to be inferred from the input filename, so the default was used";
            }
            (void)diagnostics->append(std::move(err_details));
            break;
        }
        case OutputFormatSource::inferred_from_output_filename:
        case OutputFormatSource::unable_to_infer_from_output_filename: {
            Diagnostics::ErrorDetails err_details;
            err_details.type = Diagnostics::ErrorDetails::Type::note;
            switch (output_filename_context_kind) {
            case OutputFilenameContextKind::positional:
                err_details.arg_index = output_filename_positional;
                break;
            case OutputFilenameContextKind::arg:
                err_details.arg_index = output_filename_context.index;
                err_details.arg_span = output_filename_context.value.argSpan(output_filename_context.arg);
                break;
            case OutputFilenameContextKind::unspecified:
                assert(false);
                break;
            }
            if (output_format_source == OutputFormatSource::inferred_from_output_filename) {
                err_details.msg = "the output format was inferred from the output filename";
            } else {
                err_details.msg = "the output format was unable to be inferred from the output filename, so the default was used";
            }
            (void)diagnostics->append(std::move(err_details));
            break;
        }
        case OutputFormatSource::output_format_arg: {
            Diagnostics::ErrorDetails err_details;
            err_details.type = Diagnostics::ErrorDetails::Type::note;
            err_details.arg_index = output_format_context.index;
            err_details.arg_span = output_format_context.value.argSpan(output_format_context.arg);
            err_details.msg = "the output format was specified here";
            (void)diagnostics->append(std::move(err_details));
            break;
        }
        case OutputFormatSource::inferred_from_preprocess_only: {
            Diagnostics::ErrorDetails err_details;
            err_details.type = Diagnostics::ErrorDetails::Type::note;
            err_details.arg_index = preprocess_only_context.index;
            err_details.msg = "the output format was inferred from the usage of the " +
                std::string(preprocess_only_context.arg.prefixSlice()) +
                std::string(preprocess_only_context.arg.optionWithoutPrefix(preprocess_only_context.option_len)) +
                " option";
            (void)diagnostics->append(std::move(err_details));
            break;
        }
        }
    }

    if (diagnostics->hasError()) {
        options.deinit();
        return ParseError::ParseError;
    }

    if (options.output_format == Options::OutputFormat::rcpp) options.preprocess = Options::Preprocess::only;
    if (options.input_format == Options::InputFormat::res) options.output_format = Options::OutputFormat::coff;
    if (options.input_format == Options::InputFormat::rcpp) options.preprocess = Options::Preprocess::no;

    return ParseError::Ok;
}

AllocatorError filepathWithExtension(
    std::string_view path, std::string_view ext, std::string &out) {
    out.clear();
    if (std::optional<std::string_view> dirname = dirnameOf(path); dirname.has_value()) {
        size_t end_pos = dirname->size();
        if (!isSep((*dirname)[dirname->size() - 1])) end_pos += 1;
        out.append(path.data(), end_pos);
    }
    const std::string_view stem = stemOf(path);
    out.append(stem.data(), stem.size());
    out.append(ext.data(), ext.size());
    return AllocatorError::Ok;
}

bool isSupportedInputExtension(std::string_view ext) {
    if (utils::asciiEqlIgnoreCase(ext, ".rc")) return true;
    if (utils::asciiEqlIgnoreCase(ext, ".res")) return true;
    if (utils::asciiEqlIgnoreCase(ext, ".rcpp")) return true;
    return false;
}

bool isSupportedTransformation(Options::InputFormat input, Options::OutputFormat output) {
    switch (input) {
    case Options::InputFormat::rc:
        switch (output) {
        case Options::OutputFormat::res: return true;
        case Options::OutputFormat::coff: return true;
        case Options::OutputFormat::rcpp: return true;
        }
        return false;
    case Options::InputFormat::res:
        switch (output) {
        case Options::OutputFormat::res: return false;
        case Options::OutputFormat::coff: return true;
        case Options::OutputFormat::rcpp: return false;
        }
        return false;
    case Options::InputFormat::rcpp:
        switch (output) {
        case Options::OutputFormat::res: return true;
        case Options::OutputFormat::coff: return true;
        case Options::OutputFormat::rcpp: return false;
        }
        return false;
    }
    return false;
}

bool isValidIdentifier(std::string_view str) {
    for (size_t i = 0; i < str.size(); i++) {
        const char c = str[i];
        if (c >= '0' && c <= '9') {
            if (i == 0) return false;
        } else if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_') {
        } else {
            return false;
        }
    }
    return true;
}

ParsePercentError parsePercent(std::string_view str, uint32_t &out) {
    uint32_t result = 0;
    const uint8_t radix = 10;
    std::string_view buf = str;

    enum class Prefix { none, minus };
    Prefix prefix = Prefix::none;
    switch (buf[0]) {
    case '-':
        prefix = Prefix::minus;
        buf = buf.substr(1);
        break;
    default:
        break;
    }

    for (size_t i = 0; i < buf.size(); i++) {
        const char c = buf[i];
        uint8_t digit;
        if (c >= '0' && c <= '9') {
            std::optional<uint8_t> digit_opt = utils::charToDigit(c, radix);
            if (!digit_opt.has_value()) break;
            digit = *digit_opt;
        } else {
            if (i == 0) return ParsePercentError::InvalidFormat;
            break;
        }
        if (result != 0) result *= radix;
        result += digit;
    }

    switch (prefix) {
    case Prefix::none:
        break;
    case Prefix::minus:
        result = static_cast<uint32_t>(0 - result);
        break;
    }

    out = result;
    return ParsePercentError::Ok;
}

utils::Writer::Error renderErrorMessage(
    utils::Terminal t, Diagnostics::ErrorDetails err_details,
    const std::vector<std::string_view> &args) {
    RenderSink sink;
    sink.t = &t;
    return renderErrorMessageImpl(sink, err_details, args);
}

} // namespace cli
} // namespace rc
