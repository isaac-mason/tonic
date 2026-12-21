#include "test.h"

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

#include "rc/literals.h"

using rc::code_pages::SupportedCodePage;
using rc::literals::AllocatorError;
using rc::literals::Number;
using rc::literals::SourceBytes;
using rc::literals::StringParseOptions;
using rc::literals::parseNumberLiteral;
using rc::literals::parseQuotedAsciiString;
using rc::literals::parseQuotedStringAsWideString;
using rc::literals::parseQuotedWideString;

namespace {

StringParseOptions optionsFor(SupportedCodePage output) {
    StringParseOptions options;
    options.output_code_page = output;
    return options;
}

void expectQuotedAscii(
    std::string_view expected, std::string_view slice, SupportedCodePage input,
    SupportedCodePage output) {
    std::string parsed;
    AllocatorError err =
        parseQuotedAsciiString(SourceBytes{slice, input}, optionsFor(output), parsed);
    EXPECT_EQ(AllocatorError::Ok, err);
    EXPECT_EQ(expected, std::string_view(parsed));
}

void expectQuotedWide(
    std::u16string_view expected, std::string_view slice, SupportedCodePage input,
    SupportedCodePage output) {
    std::u16string parsed;
    AllocatorError err =
        parseQuotedWideString(SourceBytes{slice, input}, optionsFor(output), parsed);
    EXPECT_EQ(AllocatorError::Ok, err);
    EXPECT_EQ(expected, std::u16string_view(parsed));
}

void expectAsciiAsWide(
    std::u16string_view expected, std::string_view slice, SupportedCodePage input,
    SupportedCodePage output) {
    std::u16string parsed;
    AllocatorError err =
        parseQuotedStringAsWideString(SourceBytes{slice, input}, optionsFor(output), parsed);
    EXPECT_EQ(AllocatorError::Ok, err);
    EXPECT_EQ(expected, std::u16string_view(parsed));
}

Number numberFor(uint32_t value, bool is_long) {
    Number n;
    n.value = value;
    n.is_long = is_long;
    return n;
}

void expectNumber(Number expected, std::string_view slice) {
    Number actual = parseNumberLiteral(SourceBytes{slice, SupportedCodePage::windows1252});
    EXPECT_EQ(expected.value, actual.value);
    EXPECT_EQ(expected.is_long, actual.is_long);
}

const std::u16string russian = u"\u043A\u0438\u0440\u0438\u043B\u043B\u0438\u0446\u0430";

std::u16string units(std::initializer_list<uint16_t> values) {
    std::u16string result;
    for (uint16_t value : values) result.push_back(static_cast<char16_t>(value));
    return result;
}

} // namespace

TEST("parse quoted ascii string") {
    expectQuotedAscii("hello", "\"hello\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii(std::string_view("\x00", 1), "\"\\x\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("\xFF" "f", "\"\\XfFf\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("\x01" "9", "\"\\19\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii(" \" ", "\" \"\" \"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("\"", "\"\\\"\"\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("\x01", "\"\\401\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("\x08\n\r\t\\", "\"\\a\\n\\r\\t\\\\\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("\x08\\N\\R\t\\", "\"\\A\\N\\R\\T\\\\\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("\\", "\"\\\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("\\b", "\"\\b\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("\\", "\"\\\r\r\r\r\r\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("", "\"\\\n\n\n\n\n\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("", "\"\\\r\n\r\n\r\n\r\n\r\n\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("", "\"\\\n    \t\r\n \r\t\n  \t\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("       ", "\"\t\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("abc    ", "\"abc\t\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("abcdefg        ", "\"abcdefg\t\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("\\      ", "\"\\\t\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("", "\"\r\r\r\r\r\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectQuotedAscii(" \n", "\"\n\r\r  \r\n \t  \"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
}

TEST("parse quoted ascii string with utf8 code page") {
    expectQuotedAscii("", "\"\"", SupportedCodePage::utf8, SupportedCodePage::windows1252);
    expectQuotedAscii("?????????", "\"кириллица\"", SupportedCodePage::utf8,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("\x2b\x2d\x2b", "\"┌─┐\"", SupportedCodePage::utf8,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("????", "\"\xf0\xf0\x80\x80\x80\"", SupportedCodePage::utf8,
                      SupportedCodePage::windows1252);
    expectQuotedAscii("??", "\"\xF2\xAF\xBA\xB4\"", SupportedCodePage::utf8,
                      SupportedCodePage::windows1252);

    expectQuotedAscii("\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD",
                      "\"\xf0\xf0\x80\x80\x80\"", SupportedCodePage::utf8,
                      SupportedCodePage::utf8);
    expectQuotedAscii("\xF2\xAF\xBA\xB4", "\"\xF2\xAF\xBA\xB4\"", SupportedCodePage::utf8,
                      SupportedCodePage::utf8);

    expectQuotedAscii("\xF0\x90\x8D\x88", "\"\\\r\n\xF0\x90\x8D\x88\"",
                      SupportedCodePage::utf8, SupportedCodePage::utf8);
}

TEST("parse quoted string with different input/output code pages") {
    expectQuotedAscii("\xE2\x82\xAC\xEF\xBF\xBD\xEF\xBF\xBD\xEF\xBF\xBD\x60\x7F",
                      "\"\x80\\x8a\\600\\612\\540\\577\"", SupportedCodePage::windows1252,
                      SupportedCodePage::utf8);
}

TEST("parse quoted wide string") {
    expectQuotedWide(u"hello", "L\"hello\"", SupportedCodePage::windows1252,
                     SupportedCodePage::windows1252);
    expectQuotedWide(units({0}), "L\"\\x\"",
                     SupportedCodePage::windows1252, SupportedCodePage::windows1252);
    expectQuotedWide(units({0xFFFF, 'f'}), "L\"\\XfFfFf\"",
                     SupportedCodePage::windows1252, SupportedCodePage::windows1252);
    expectQuotedWide(units({0x9493, '3', '3'}), "L\"\\111222333\"",
                     SupportedCodePage::windows1252, SupportedCodePage::windows1252);
    expectQuotedWide(units({0xFF01}), "L\"\\777401\"",
                     SupportedCodePage::windows1252, SupportedCodePage::windows1252);
    expectQuotedWide(u"abcdefg       ", "L\"abcdefg\t\"", SupportedCodePage::windows1252,
                     SupportedCodePage::windows1252);
    expectQuotedWide(u"\u00F0\u00F0\u20AC\u20AC\u20AC", "L\"\xf0\xf0\x80\x80\x80\"",
                     SupportedCodePage::windows1252, SupportedCodePage::windows1252);
    expectQuotedWide(u"", "L\"\\H\"", SupportedCodePage::windows1252,
                     SupportedCodePage::windows1252);
}

TEST("parse quoted wide string with utf8 code page") {
    expectQuotedWide(u"", "L\"\"", SupportedCodePage::utf8, SupportedCodePage::windows1252);
    expectQuotedWide(russian, "L\"кириллица\"", SupportedCodePage::utf8,
                     SupportedCodePage::windows1252);
    expectQuotedWide(u"\uFFFD\uFFFD\uFFFD\uFFFD", "L\"\xf0\xf0\x80\x80\x80\"",
                     SupportedCodePage::utf8, SupportedCodePage::windows1252);
}

TEST("parse quoted ascii string as wide string") {
    expectAsciiAsWide(russian, "\"кириллица\"", SupportedCodePage::utf8,
                      SupportedCodePage::windows1252);
    expectAsciiAsWide(u"\\H", "\"\\H\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectAsciiAsWide(u"", "L\"\\H\"", SupportedCodePage::windows1252,
                      SupportedCodePage::windows1252);
    expectAsciiAsWide(units({0x12, '3', '4'}), "\"\\x1234\"",
                      SupportedCodePage::windows1252, SupportedCodePage::windows1252);
    expectAsciiAsWide(units({0x1234}), "L\"\\x1234\"",
                      SupportedCodePage::windows1252, SupportedCodePage::windows1252);
}

TEST("parse number literal") {
    expectNumber(numberFor(0, false), "0");
    expectNumber(numberFor(1, false), "1");
    expectNumber(numberFor(1, true), "1L");
    expectNumber(numberFor(1, true), "1l");
    expectNumber(numberFor(1, false), "1garbageL");
    expectNumber(numberFor(4294967295u, false), "4294967295");
    expectNumber(numberFor(0, false), "4294967296");
    expectNumber(numberFor(1, true), "4294967297L");

    const Number big_overflow = parseNumberLiteral(SourceBytes{
        "1000000000000000000000000000000000000000000000000000000000000000000000000000000090000000001",
        SupportedCodePage::windows1252});
    EXPECT_EQ(4100654081u, big_overflow.value);
    EXPECT_EQ(false, big_overflow.is_long);
    EXPECT_EQ(static_cast<uint16_t>(1025), big_overflow.asWord());

    expectNumber(numberFor(0x20, false), "0x20");
    expectNumber(numberFor(0x2A, true), "0x2AL");
    expectNumber(numberFor(0x2A, true), "0x2aL");
    expectNumber(numberFor(0x2A, true), "0x2aL");

    expectNumber(numberFor(16, false), "0o20");
    expectNumber(numberFor(16, true), "0o20L");
    expectNumber(numberFor(2, false), "0o29");
    expectNumber(numberFor(0, false), "0O29");

    expectNumber(numberFor(0xFFFFFFFF, false), "-1");
    expectNumber(numberFor(0xFFFFFFFE, false), "~1");
    expectNumber(numberFor(0xFFFFFFFF, true), "-4294967297L");
    expectNumber(numberFor(0xFFFFFFFE, true), "~4294967297L");
    expectNumber(numberFor(0xFFFFFFFD, false), "-0X3");

    expectNumber(numberFor(0x2A, true), "0x2aL5");
}
