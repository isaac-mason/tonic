#include "test.h"

#include <cstdint>
#include <string>
#include <string_view>

#include "rc/code_pages.h"
#include "rc/literals.h"
#include "rc/res.h"

using rc::code_pages::SupportedCodePage;
using rc::literals::SourceBytes;
using rc::literals::StringParseOptions;
using rc::res::AllocatorError;
using rc::res::FixedFileInfo;
using rc::res::ForcedOrdinal;
using rc::res::NameOrOrdinal;
using rc::res::ParseAcceleratorKeyStringError;
using rc::res::parseAcceleratorKeyString;

namespace {

NameOrOrdinal fromString(std::string_view slice, SupportedCodePage code_page) {
    NameOrOrdinal result;
    AllocatorError err = NameOrOrdinal::fromString(SourceBytes{slice, code_page}, result);
    EXPECT_EQ(AllocatorError::Ok, err);
    return result;
}

NameOrOrdinal expectedName(std::u16string_view name) {
    return NameOrOrdinal(std::u16string(name));
}

NameOrOrdinal expectedOrdinal(uint16_t ordinal) {
    return NameOrOrdinal(ordinal);
}

void expectNameOrOrdinal(const NameOrOrdinal &expected, const NameOrOrdinal &actual) {
    if (expected.tag == NameOrOrdinal::Tag::name) {
        EXPECT_EQ(NameOrOrdinal::Tag::name, actual.tag);
        if (actual.tag == NameOrOrdinal::Tag::name) {
            EXPECT_EQ(expected.name, actual.name);
        }
    } else {
        EXPECT_EQ(NameOrOrdinal::Tag::ordinal, actual.tag);
        if (actual.tag == NameOrOrdinal::Tag::ordinal) {
            EXPECT_EQ(expected.ordinal, actual.ordinal);
        }
    }
}

StringParseOptions optionsFor(SupportedCodePage output) {
    StringParseOptions options;
    options.output_code_page = output;
    return options;
}

void expectAccel(
    uint16_t expected, std::string_view slice, bool is_virt,
    SupportedCodePage input, SupportedCodePage output) {
    uint16_t out = 0;
    ParseAcceleratorKeyStringError err = parseAcceleratorKeyString(
        SourceBytes{slice, input}, is_virt, optionsFor(output), out);
    EXPECT_EQ(ParseAcceleratorKeyStringError::Ok, err);
    EXPECT_EQ(expected, out);
}

void expectAccelError(
    ParseAcceleratorKeyStringError expected_err, std::string_view slice,
    bool is_virt, SupportedCodePage input, SupportedCodePage output) {
    uint16_t out = 0;
    ParseAcceleratorKeyStringError err = parseAcceleratorKeyString(
        SourceBytes{slice, input}, is_virt, optionsFor(output), out);
    EXPECT_EQ(expected_err, err);
}

uint16_t forcedFromBytes(std::string_view slice, SupportedCodePage code_page) {
    return ForcedOrdinal::fromBytes(SourceBytes{slice, code_page});
}

} // namespace

TEST("NameOrOrdinal") {
    // zero is treated as a string
    expectNameOrOrdinal(
        expectedName(u"0"),
        fromString("0", SupportedCodePage::windows1252));
    // any non-digit byte invalidates the number
    expectNameOrOrdinal(
        expectedName(u"1A"),
        fromString("1a", SupportedCodePage::windows1252));
    expectNameOrOrdinal(
        expectedName(u"1\u00FF"),
        fromString("1\xff", SupportedCodePage::windows1252));
    expectNameOrOrdinal(
        expectedName(u"1\u20AC"),
        fromString("1\xE2\x82\xAC", SupportedCodePage::utf8));
    expectNameOrOrdinal(
        expectedName(u"1\uFFFD"),
        fromString("1\x80", SupportedCodePage::utf8));
    // same with overflow that resolves to 0
    expectNameOrOrdinal(
        expectedName(u"65536"),
        fromString("65536", SupportedCodePage::windows1252));
    // hex zero is also treated as a string
    expectNameOrOrdinal(
        expectedName(u"0X0"),
        fromString("0x0", SupportedCodePage::windows1252));
    // hex numbers work
    expectNameOrOrdinal(
        expectedOrdinal(0x100),
        fromString("0x100", SupportedCodePage::windows1252));
    // only the first 4 hex digits matter
    expectNameOrOrdinal(
        expectedOrdinal(0x1234),
        fromString("0X12345", SupportedCodePage::windows1252));
    // octal is not supported so it gets treated as a string
    expectNameOrOrdinal(
        expectedName(u"0O1234"),
        fromString("0o1234", SupportedCodePage::windows1252));
    // overflow wraps
    expectNameOrOrdinal(
        expectedOrdinal(static_cast<uint16_t>(65635)),
        fromString("65635", SupportedCodePage::windows1252));
    // non-hex-digits in a hex literal are treated as a terminator
    expectNameOrOrdinal(
        expectedOrdinal(0x4),
        fromString("0x4n", SupportedCodePage::windows1252));
    expectNameOrOrdinal(
        expectedOrdinal(0xFA),
        fromString("0xFAZ92348", SupportedCodePage::windows1252));
    // 0 at the start is allowed
    expectNameOrOrdinal(
        expectedOrdinal(50),
        fromString("050", SupportedCodePage::windows1252));
    // limit of 256 UTF-16 code units, can cut off between a surrogate pair
    {
        const char expected_u8_bytes[] =
            "00614982008907933748980730280674788429543776231864944218790698304852300002973622122844631429099469274282385299397783838528QFFL7SHNSIETG0QKLR1UYPBTUV1PMFQRRA0VJDG354GQEDJMUPGPP1W1EXVNTZVEIZ6K3IPQM1AWGEYALMEODYVEZGOD3MFMGEY8FNR4JUETTB1PZDEWSNDRGZUA8SNXP3NGO";
        std::u16string expected;
        for (size_t i = 0; expected_u8_bytes[i] != 0; i++) {
            expected.push_back(static_cast<char16_t>(static_cast<uint8_t>(expected_u8_bytes[i])));
        }
        expected.push_back(static_cast<char16_t>(0xD801));
        std::string input =
            "00614982008907933748980730280674788429543776231864944218790698304852300002973622122844631429099469274282385299397783838528qffL7ShnSIETg0qkLr1UYpbtuv1PMFQRRa0VjDG354GQedJmUPgpp1w1ExVnTzVEiz6K3iPqM1AWGeYALmeODyvEZGOD3MfmGey8fnR4jUeTtB1PzdeWsNDrGzuA8Snxp3NGO";
        input += "\xF0\x90\x90\xB7";
        expectNameOrOrdinal(
            expectedName(expected),
            fromString(input, SupportedCodePage::utf8));
    }
}

TEST("NameOrOrdinal code page awareness") {
    expectNameOrOrdinal(
        expectedName(u"\uFFFD\uFFFD\U00010437"),
        fromString("\xF0\x80\x80\U00010437", SupportedCodePage::utf8));
    // The UTF-8 representation of 𐐷 is 0xF0 0x90 0x90 0xB7. In order to provide valid
    // UTF-8 to utf8ToUtf16LeStringLiteral, it uses the UTF-8 representation of the codepoint
    // <U+0x90> which is 0xC2 0x90. The code units in the expected UTF-16 string are:
    // { 0x00F0, 0x20AC, 0x20AC, 0x00F0, 0x0090, 0x0090, 0x00B7 }
    const char16_t units[] = {
        0x00F0, 0x20AC, 0x20AC, 0x00F0, 0x0090, 0x0090, 0x00B7,
    };
    expectNameOrOrdinal(
        expectedName(std::u16string_view(units, 7)),
        fromString("\xF0\x80\x80\U00010437", SupportedCodePage::windows1252));
}

TEST("accelerator keys") {
    expectAccel(1, "\"^a\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);
    expectAccel(1, "\"^A\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);
    expectAccel(26, "\"^Z\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);
    expectAccel('^', "\"^^\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);

    expectAccel('a', "\"a\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);
    expectAccel(0x6162, "\"ab\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);

    expectAccel('C', "\"c\"", true, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);
    expectAccel(0x6363, "\"cc\"", true, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);

    // \x00 or any escape that evaluates to zero acts as a terminator, everything past it
    // is ignored
    expectAccel('a', "\"a\\0bcdef\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);

    // \x80 is € in Windows-1252, which is Unicode codepoint 20AC
    expectAccel(0x20AC, "\"\x80\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);
    // This depends on the code page, though, with codepage 65001, \x80
    // on its own is invalid UTF-8 so it gets converted to the replacement character
    expectAccel(0xFFFD, "\"\x80\"", false, SupportedCodePage::utf8,
                SupportedCodePage::windows1252);
    expectAccel(0xCCAC, "\"\x80\x80\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);
    // This also behaves the same with escaped characters
    expectAccel(0x20AC, "\"\\x80\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);
    // Even with utf8 code page
    expectAccel(0x20AC, "\"\\x80\"", false, SupportedCodePage::utf8,
                SupportedCodePage::windows1252);
    expectAccel(0xCCAC, "\"\\x80\\x80\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);
    // Wide string with the actual characters behaves like the ASCII string version
    expectAccel(0xCCAC, "L\"\x80\x80\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);
    // But wide string with escapes behaves differently
    expectAccel(0x8080, "L\"\\x80\\x80\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);
    // and invalid escapes within wide strings get skipped
    expectAccel('z', "L\"\\Hz\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::windows1252);

    // any non-A-Z codepoints are illegal
    expectAccelError(ParseAcceleratorKeyStringError::ControlCharacterOutOfRange,
                     "\"^\x83\"", false, SupportedCodePage::windows1252,
                     SupportedCodePage::windows1252);
    expectAccelError(ParseAcceleratorKeyStringError::ControlCharacterOutOfRange,
                     "\"^1\"", false, SupportedCodePage::windows1252,
                     SupportedCodePage::windows1252);
    expectAccelError(ParseAcceleratorKeyStringError::InvalidControlCharacter,
                     "\"^\"", false, SupportedCodePage::windows1252,
                     SupportedCodePage::windows1252);
    expectAccelError(ParseAcceleratorKeyStringError::EmptyAccelerator,
                     "\"\"", false, SupportedCodePage::windows1252,
                     SupportedCodePage::windows1252);
    expectAccelError(ParseAcceleratorKeyStringError::AcceleratorTooLong,
                     "\"hello\"", false, SupportedCodePage::windows1252,
                     SupportedCodePage::windows1252);
    expectAccelError(ParseAcceleratorKeyStringError::ControlCharacterOutOfRange,
                     "\"^\x80\"", false, SupportedCodePage::windows1252,
                     SupportedCodePage::windows1252);

    // Invalid UTF-8 gets converted to 0xFFFD, multiple invalids get shifted and added together
    // The behavior is the same for ascii and wide strings
    expectAccel(0xFCFD, "\"\x80\x80\"", false, SupportedCodePage::utf8,
                SupportedCodePage::windows1252);
    expectAccel(0xFCFD, "L\"\x80\x80\"", false, SupportedCodePage::utf8,
                SupportedCodePage::windows1252);

    // Codepoints >= 0x10000
    expectAccel(0xDD00, "\"\xF0\x90\x84\x80\"", false, SupportedCodePage::utf8,
                SupportedCodePage::windows1252);
    expectAccel(0xDD00, "L\"\xF0\x90\x84\x80\"", false, SupportedCodePage::utf8,
                SupportedCodePage::windows1252);
    expectAccel(0x9C01, "\"\xF4\x80\x80\x81\"", false, SupportedCodePage::utf8,
                SupportedCodePage::windows1252);
    // anything before or after a codepoint >= 0x10000 causes an error
    expectAccelError(ParseAcceleratorKeyStringError::AcceleratorTooLong,
                     "\"a\xF0\x90\x80\x80\"", false, SupportedCodePage::utf8,
                     SupportedCodePage::windows1252);
    expectAccelError(ParseAcceleratorKeyStringError::AcceleratorTooLong,
                     "\"\xF0\x90\x80\x80" "a\"", false, SupportedCodePage::utf8,
                     SupportedCodePage::windows1252);

    // Misc special cases
    expectAccel(0xFFFD, "\"\\777\"", false, SupportedCodePage::utf8,
                SupportedCodePage::utf8);
    expectAccel(0xFFFF, "L\"\\7777777\"", false, SupportedCodePage::utf8,
                SupportedCodePage::utf8);
    expectAccel(0x01, "L\"\\200001\"", false, SupportedCodePage::utf8,
                SupportedCodePage::utf8);
    // Escape of a codepoint >= 0x10000 omits the high surrogate pair
    expectAccel(0xDF48, "L\"\\\U00010348\"", false, SupportedCodePage::utf8,
                SupportedCodePage::utf8);
    // Invalid escape code is skipped, allows for 2 codepoints afterwards
    expectAccel(0x7878, "L\"\\kxx\"", false, SupportedCodePage::utf8,
                SupportedCodePage::utf8);
    // Escape of a codepoint >= 0x10000 allows for a codepoint afterwards
    expectAccel(0x4878, "L\"\\\U00010348x\"", false, SupportedCodePage::utf8,
                SupportedCodePage::utf8);
    // Input code page of 1252, output code page of utf-8
    expectAccel(0xFFFD, "\"\\270\"", false, SupportedCodePage::windows1252,
                SupportedCodePage::utf8);
}

TEST("forced ordinal") {
    EXPECT_EQ(static_cast<uint16_t>(3200),
              forcedFromBytes("3200", SupportedCodePage::windows1252));
    EXPECT_EQ(static_cast<uint16_t>(0x33),
              forcedFromBytes("1+1", SupportedCodePage::windows1252));
    EXPECT_EQ(static_cast<uint16_t>(65531),
              forcedFromBytes("1!", SupportedCodePage::windows1252));

    EXPECT_EQ(static_cast<uint16_t>(0x122),
              forcedFromBytes("0\x8C", SupportedCodePage::windows1252));
    EXPECT_EQ(static_cast<uint16_t>(0x122),
              forcedFromBytes("0\xC5\x92", SupportedCodePage::utf8));

    // invalid UTF-8 gets converted to 0xFFFD (replacement char) and then interpreted as a digit
    EXPECT_EQ(static_cast<uint16_t>(0xFFCD),
              forcedFromBytes("0\x81", SupportedCodePage::utf8));
    // codepoints >= 0x10000
    EXPECT_EQ(static_cast<uint16_t>(0x49F2),
              forcedFromBytes("0\U00010002", SupportedCodePage::utf8));
    EXPECT_EQ(static_cast<uint16_t>(0x4AF0),
              forcedFromBytes("0\U00010100", SupportedCodePage::utf8));

    // From UTF-16
    EXPECT_EQ(static_cast<uint16_t>(0x122),
              ForcedOrdinal::fromUtf16Le(u"0\u0152"));
    EXPECT_EQ(static_cast<uint16_t>(0x4AF0),
              ForcedOrdinal::fromUtf16Le(u"0\U00010100"));
}

TEST("FixedFileInfo.Version") {
    FixedFileInfo::Version version;
    version.parts = {1, 2, 3, 4};
    EXPECT_EQ(static_cast<uint32_t>(0x00010002), version.mostSignificantCombinedParts());
    EXPECT_EQ(static_cast<uint32_t>(0x00030004), version.leastSignificantCombinedParts());
}
