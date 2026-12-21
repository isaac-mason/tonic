#include "test.h"

#include <optional>
#include <string_view>

#include "rc/code_pages.h"

using rc::code_pages::Codepoint;
using rc::code_pages::SupportedCodePage;
using rc::code_pages::codepointAt;

TEST("Utf8.WellFormedDecoder") {
    std::string_view invalid_utf8("\xF0\x80", 2);
    Codepoint decoded = rc::code_pages::Utf8::WellFormedDecoder::decode(invalid_utf8);
    EXPECT_EQ(Codepoint::invalid, decoded.value);
    EXPECT_EQ(static_cast<size_t>(2), decoded.byte_len);
}

TEST("codepointAt invalid utf8") {
    {
        std::string_view invalid_utf8("\xf0\xf0\x80\x80\x80", 5);
        EXPECT_EQ((Codepoint{Codepoint::invalid, 1}),
            codepointAt(SupportedCodePage::utf8, 0, invalid_utf8).value());
        EXPECT_EQ((Codepoint{Codepoint::invalid, 2}),
            codepointAt(SupportedCodePage::utf8, 1, invalid_utf8).value());
        EXPECT_EQ((Codepoint{Codepoint::invalid, 1}),
            codepointAt(SupportedCodePage::utf8, 3, invalid_utf8).value());
        EXPECT_EQ((Codepoint{Codepoint::invalid, 1}),
            codepointAt(SupportedCodePage::utf8, 4, invalid_utf8).value());
        EXPECT_EQ(std::nullopt, codepointAt(SupportedCodePage::utf8, 5, invalid_utf8));
    }

    {
        std::string_view invalid_utf8("\xE1\xA0\xC0", 3);
        EXPECT_EQ((Codepoint{Codepoint::invalid, 2}),
            codepointAt(SupportedCodePage::utf8, 0, invalid_utf8).value());
        EXPECT_EQ((Codepoint{Codepoint::invalid, 1}),
            codepointAt(SupportedCodePage::utf8, 2, invalid_utf8).value());
        EXPECT_EQ(std::nullopt, codepointAt(SupportedCodePage::utf8, 3, invalid_utf8));
    }

    {
        std::string_view invalid_utf8("\xD2", 1);
        EXPECT_EQ((Codepoint{Codepoint::invalid, 1}),
            codepointAt(SupportedCodePage::utf8, 0, invalid_utf8).value());
        EXPECT_EQ(std::nullopt, codepointAt(SupportedCodePage::utf8, 1, invalid_utf8));
    }

    {
        std::string_view invalid_utf8("\xE1\xA0", 2);
        EXPECT_EQ((Codepoint{Codepoint::invalid, 2}),
            codepointAt(SupportedCodePage::utf8, 0, invalid_utf8).value());
        EXPECT_EQ(std::nullopt, codepointAt(SupportedCodePage::utf8, 2, invalid_utf8));
    }

    {
        std::string_view invalid_utf8("\xC5\xFF", 2);
        EXPECT_EQ((Codepoint{Codepoint::invalid, 1}),
            codepointAt(SupportedCodePage::utf8, 0, invalid_utf8).value());
        EXPECT_EQ((Codepoint{Codepoint::invalid, 1}),
            codepointAt(SupportedCodePage::utf8, 1, invalid_utf8).value());
        EXPECT_EQ(std::nullopt, codepointAt(SupportedCodePage::utf8, 2, invalid_utf8));
    }

    {
        // encoded high surrogate
        std::string_view invalid_utf8("\xED\xA0\xBD", 3);
        EXPECT_EQ((Codepoint{Codepoint::invalid, 2}),
            codepointAt(SupportedCodePage::utf8, 0, invalid_utf8).value());
        EXPECT_EQ((Codepoint{Codepoint::invalid, 1}),
            codepointAt(SupportedCodePage::utf8, 2, invalid_utf8).value());
    }
}

TEST("codepointAt utf8 encoded") {
    std::string_view utf8_encoded("\xC2\xB2", 2);

    // with code page utf8
    EXPECT_EQ((Codepoint{0xB2, 2}),
        codepointAt(SupportedCodePage::utf8, 0, utf8_encoded).value());
    EXPECT_EQ(std::nullopt, codepointAt(SupportedCodePage::utf8, 2, utf8_encoded));

    // with code page windows1252
    EXPECT_EQ((Codepoint{0xC2, 1}),
        codepointAt(SupportedCodePage::windows1252, 0, utf8_encoded).value());
    EXPECT_EQ((Codepoint{0xB2, 1}),
        codepointAt(SupportedCodePage::windows1252, 1, utf8_encoded).value());
    EXPECT_EQ(std::nullopt, codepointAt(SupportedCodePage::windows1252, 2, utf8_encoded));
}

TEST("codepointAt windows1252 encoded") {
    std::string_view windows1252_encoded("\xB2", 1);

    // with code page utf8
    EXPECT_EQ((Codepoint{Codepoint::invalid, 1}),
        codepointAt(SupportedCodePage::utf8, 0, windows1252_encoded).value());
    EXPECT_EQ(std::nullopt, codepointAt(SupportedCodePage::utf8, 2, windows1252_encoded));

    // with code page windows1252
    EXPECT_EQ((Codepoint{0xB2, 1}),
        codepointAt(SupportedCodePage::windows1252, 0, windows1252_encoded).value());
    EXPECT_EQ(std::nullopt, codepointAt(SupportedCodePage::windows1252, 1, windows1252_encoded));
}
