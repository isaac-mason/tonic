#include "rc/code_pages.h"

#include <algorithm>
#include <cassert>

#include "rc/utils.h"
#include "rc/windows1252.h"

namespace rc {
namespace code_pages {

namespace {

const struct {
    uint16_t identifier;
    CodePage code_page;
} code_page_entries[] = {
    { 1252, CodePage::windows1252 },
    { 65001, CodePage::utf8 },
    { 37, CodePage::ibm037 },
    { 437, CodePage::ibm437 },
    { 500, CodePage::ibm500 },
    { 708, CodePage::asmo708 },
    { 709, CodePage::asmo449plus },
    { 710, CodePage::transparent_arabic },
    { 720, CodePage::dos720 },
    { 737, CodePage::ibm737 },
    { 775, CodePage::ibm775 },
    { 850, CodePage::ibm850 },
    { 852, CodePage::ibm852 },
    { 855, CodePage::ibm855 },
    { 857, CodePage::ibm857 },
    { 858, CodePage::ibm00858 },
    { 860, CodePage::ibm860 },
    { 861, CodePage::ibm861 },
    { 862, CodePage::dos862 },
    { 863, CodePage::ibm863 },
    { 864, CodePage::ibm864 },
    { 865, CodePage::ibm865 },
    { 866, CodePage::cp866 },
    { 869, CodePage::ibm869 },
    { 870, CodePage::ibm870 },
    { 874, CodePage::windows874 },
    { 875, CodePage::cp875 },
    { 932, CodePage::shift_jis },
    { 936, CodePage::gb2312 },
    { 949, CodePage::ks_c_5601_1987 },
    { 950, CodePage::big5 },
    { 1026, CodePage::ibm1026 },
    { 1047, CodePage::ibm01047 },
    { 1140, CodePage::ibm01140 },
    { 1141, CodePage::ibm01141 },
    { 1142, CodePage::ibm01142 },
    { 1143, CodePage::ibm01143 },
    { 1144, CodePage::ibm01144 },
    { 1145, CodePage::ibm01145 },
    { 1146, CodePage::ibm01146 },
    { 1147, CodePage::ibm01147 },
    { 1148, CodePage::ibm01148 },
    { 1149, CodePage::ibm01149 },
    { 1200, CodePage::utf16 },
    { 1201, CodePage::utf16_fffe },
    { 1250, CodePage::windows1250 },
    { 1251, CodePage::windows1251 },
    { 1253, CodePage::windows1253 },
    { 1254, CodePage::windows1254 },
    { 1255, CodePage::windows1255 },
    { 1256, CodePage::windows1256 },
    { 1257, CodePage::windows1257 },
    { 1258, CodePage::windows1258 },
    { 1361, CodePage::johab },
    { 10000, CodePage::macintosh },
    { 10001, CodePage::x_mac_japanese },
    { 10002, CodePage::x_mac_chinesetrad },
    { 10003, CodePage::x_mac_korean },
    { 10004, CodePage::x_mac_arabic },
    { 10005, CodePage::x_mac_hebrew },
    { 10006, CodePage::x_mac_greek },
    { 10007, CodePage::x_mac_cyrillic },
    { 10008, CodePage::x_mac_chinesesimp },
    { 10010, CodePage::x_mac_romanian },
    { 10017, CodePage::x_mac_ukranian },
    { 10021, CodePage::x_mac_thai },
    { 10029, CodePage::x_mac_ce },
    { 10079, CodePage::x_mac_icelandic },
    { 10081, CodePage::x_mac_turkish },
    { 10082, CodePage::x_mac_croatian },
    { 12000, CodePage::utf32 },
    { 12001, CodePage::utf32_be },
    { 20000, CodePage::x_chinese_cns },
    { 20001, CodePage::x_cp20001 },
    { 20002, CodePage::x_chinese_eten },
    { 20003, CodePage::x_cp20003 },
    { 20004, CodePage::x_cp20004 },
    { 20005, CodePage::x_cp20005 },
    { 20105, CodePage::x_ia5 },
    { 20106, CodePage::x_ia5_german },
    { 20107, CodePage::x_ia5_swedish },
    { 20108, CodePage::x_ia5_norwegian },
    { 20127, CodePage::us_ascii },
    { 20261, CodePage::x_cp20261 },
    { 20269, CodePage::x_cp20269 },
    { 20273, CodePage::ibm273 },
    { 20277, CodePage::ibm277 },
    { 20278, CodePage::ibm278 },
    { 20280, CodePage::ibm280 },
    { 20284, CodePage::ibm284 },
    { 20285, CodePage::ibm285 },
    { 20290, CodePage::ibm290 },
    { 20297, CodePage::ibm297 },
    { 20420, CodePage::ibm420 },
    { 20423, CodePage::ibm423 },
    { 20424, CodePage::ibm424 },
    { 20833, CodePage::x_ebcdic_korean_extended },
    { 20838, CodePage::ibm_thai },
    { 20866, CodePage::koi8_r },
    { 20871, CodePage::ibm871 },
    { 20880, CodePage::ibm880 },
    { 20905, CodePage::ibm905 },
    { 20924, CodePage::ibm00924 },
    { 20932, CodePage::euc_jp_jis },
    { 20936, CodePage::x_cp20936 },
    { 20949, CodePage::x_cp20949 },
    { 21025, CodePage::cp1025 },
    { 21866, CodePage::koi8_u },
    { 28591, CodePage::iso8859_1 },
    { 28592, CodePage::iso8859_2 },
    { 28593, CodePage::iso8859_3 },
    { 28594, CodePage::iso8859_4 },
    { 28595, CodePage::iso8859_5 },
    { 28596, CodePage::iso8859_6 },
    { 28597, CodePage::iso8859_7 },
    { 28598, CodePage::iso8859_8 },
    { 28599, CodePage::iso8859_9 },
    { 28603, CodePage::iso8859_13 },
    { 28605, CodePage::iso8859_15 },
    { 29001, CodePage::x_europa },
    { 38598, CodePage::is8859_8_i },
    { 50220, CodePage::iso2022_jp },
    { 50221, CodePage::cs_iso2022_jp },
    { 50222, CodePage::iso2022_jp_jis_x },
    { 50225, CodePage::iso2022_kr },
    { 50227, CodePage::x_cp50227 },
    { 50229, CodePage::iso2022_chinesetrad },
    { 50930, CodePage::ebcdic_jp_katakana_extended },
    { 50931, CodePage::ebcdic_us_ca_jp },
    { 50933, CodePage::ebcdic_kr_extended },
    { 50935, CodePage::ebcdic_chinesesimp_extended },
    { 50936, CodePage::ebcdic_chinesesimp },
    { 50937, CodePage::ebcdic_us_ca_chinesetrad },
    { 50939, CodePage::ebcdic_jp_latin_extended },
    { 51932, CodePage::euc_jp },
    { 51936, CodePage::euc_cn },
    { 51949, CodePage::euc_kr },
    { 51950, CodePage::euc_chinesetrad },
    { 52936, CodePage::hz_gb2312 },
    { 54936, CodePage::gb18030 },
    { 57002, CodePage::x_iscii_de },
    { 57003, CodePage::x_iscii_be },
    { 57004, CodePage::x_iscii_ta },
    { 57005, CodePage::x_iscii_te },
    { 57006, CodePage::x_iscii_as },
    { 57007, CodePage::x_iscii_or },
    { 57008, CodePage::x_iscii_ka },
    { 57009, CodePage::x_iscii_ma },
    { 57010, CodePage::x_iscii_gu },
    { 57011, CodePage::x_iscii_pa },
    { 65000, CodePage::utf7 },
};

} // namespace

bool isSupported(CodePage code_page) {
    uint16_t value = static_cast<uint16_t>(code_page);
    return value == static_cast<uint16_t>(SupportedCodePage::windows1252) ||
           value == static_cast<uint16_t>(SupportedCodePage::utf8);
}

GetByIdentifierError getByIdentifier(uint16_t identifier, CodePage &out) {
    for (const auto &entry : code_page_entries) {
        if (identifier == entry.identifier) {
            out = entry.code_page;
            return GetByIdentifierError::Ok;
        }
    }
    return GetByIdentifierError::InvalidCodePage;
}

GetByIdentifierEnsureSupportedError getByIdentifierEnsureSupported(uint16_t identifier, SupportedCodePage &out) {
    CodePage code_page;
    GetByIdentifierError err = getByIdentifier(identifier, code_page);
    if (err != GetByIdentifierError::Ok) return GetByIdentifierEnsureSupportedError::InvalidCodePage;
    if (isSupported(code_page)) {
        out = static_cast<SupportedCodePage>(static_cast<uint16_t>(code_page));
        return GetByIdentifierEnsureSupportedError::Ok;
    }
    return GetByIdentifierEnsureSupportedError::UnsupportedCodePage;
}

std::optional<Codepoint> codepointAt(SupportedCodePage code_page, size_t index, std::string_view bytes) {
    if (index >= bytes.size()) return std::nullopt;
    switch (code_page) {
    case SupportedCodePage::windows1252: {
        // All byte values have a representation, so just convert the byte
        return Codepoint{
            windows1252::toCodepoint(static_cast<uint8_t>(bytes[index])),
            1,
        };
    }
    case SupportedCodePage::utf8:
        return Utf8::WellFormedDecoder::decode(bytes.substr(index));
    }
    return std::nullopt;
}

std::optional<uint8_t> Utf8::WellFormedDecoder::sequenceLength(uint8_t first_byte) {
    if (first_byte <= 0x7F) return 1;
    if (first_byte >= 0xC2 && first_byte <= 0xDF) return 2;
    if (first_byte >= 0xE0 && first_byte <= 0xEF) return 3;
    if (first_byte >= 0xF0 && first_byte <= 0xF4) return 4;
    return std::nullopt;
}

bool Utf8::WellFormedDecoder::isContinuationByte(uint8_t byte) {
    return byte >= 0x80 && byte <= 0xBF;
}

Codepoint Utf8::WellFormedDecoder::decode(std::string_view bytes) {
    assert(bytes.size() > 0);
    uint8_t first_byte = static_cast<uint8_t>(bytes[0]);
    std::optional<uint8_t> expected_len_opt = sequenceLength(first_byte);
    if (!expected_len_opt.has_value()) {
        return Codepoint{Codepoint::invalid, 1};
    }
    uint8_t expected_len = *expected_len_opt;
    if (expected_len == 1) return Codepoint{first_byte, 1};

    uint32_t value = first_byte & 0b00011111;
    uint8_t byte_index = 1;
    size_t limit = std::min(bytes.size(), static_cast<size_t>(expected_len));
    while (byte_index < limit) {
        uint8_t byte = static_cast<uint8_t>(bytes[byte_index]);
        // See Table 3-7 of D92 in Chapter 3 of the Unicode Standard
        bool valid;
        if (byte_index == 1) {
            switch (first_byte) {
            case 0xE0:
                valid = byte >= 0xA0 && byte <= 0xBF;
                break;
            case 0xED:
                valid = byte >= 0x80 && byte <= 0x9F;
                break;
            case 0xF0:
                valid = byte >= 0x90 && byte <= 0xBF;
                break;
            case 0xF4:
                valid = byte >= 0x80 && byte <= 0x8F;
                break;
            default:
                valid = byte >= 0x80 && byte <= 0xBF;
                break;
            }
        } else {
            valid = byte >= 0x80 && byte <= 0xBF;
        }

        if (!valid) {
            uint8_t len = byte_index;
            // Only include the byte in the invalid sequence if it's in the range
            // of a continuation byte. All other values should not be included in the
            // invalid sequence.
            if (isContinuationByte(byte)) len += 1;
            return Codepoint{Codepoint::invalid, len};
        }

        value = (value << 6) & 0x1FFFFF;
        value |= byte & 0b00111111;
        byte_index += 1;
    }
    if (byte_index != expected_len) {
        return Codepoint{Codepoint::invalid, byte_index};
    }
    return Codepoint{value, expected_len};
}

} // namespace code_pages
} // namespace rc
