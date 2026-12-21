#include "test.h"

#include <initializer_list>
#include <string_view>

#include "rc/lex.h"

using rc::code_pages::SupportedCodePage;
using rc::lex::LexError;
using rc::lex::Lexer;
using rc::lex::Token;

namespace {

void testLexNormal(std::string_view source, std::initializer_list<Token::Id> expected_tokens) {
    Lexer lexer = Lexer::init(source, Lexer::LexerOptions{});
    for (Token::Id expected_token_id : expected_tokens) {
        Token token{};
        LexError err = lexer.nextNormal(token);
        EXPECT_EQ(LexError::Ok, err);
        EXPECT_EQ(expected_token_id, token.id);
    }
    Token last_token{};
    LexError err = lexer.nextNormal(last_token);
    EXPECT_EQ(LexError::Ok, err);
    EXPECT_EQ(Token::Id::eof, last_token.id);
}

struct FirstTokenResult {
    LexError err;
    Token token;
};

FirstTokenResult firstToken(std::string_view source, SupportedCodePage default_code_page) {
    Lexer::LexerOptions options;
    options.default_code_page = default_code_page;
    Lexer lexer = Lexer::init(source, options);
    FirstTokenResult result{};
    result.err = lexer.next(Lexer::LexMethod::normal, result.token);
    return result;
}

void expectToken(Token::Id id, size_t start, size_t end, size_t line_number, const Token &token) {
    EXPECT_EQ(id, token.id);
    EXPECT_EQ(start, token.start);
    EXPECT_EQ(end, token.end);
    EXPECT_EQ(line_number, token.line_number);
}

} // namespace

TEST("normal: numbers") {
    testLexNormal("1", {Token::Id::number});
    testLexNormal("-1", {Token::Id::number});
    testLexNormal("- 1", {Token::Id::number, Token::Id::number});
    testLexNormal("-a", {Token::Id::number});
}

TEST("normal: string literals") {
    testLexNormal("\"\"", {Token::Id::quoted_ascii_string});
    testLexNormal("\" \"\" \"", {Token::Id::quoted_ascii_string});
}

TEST("superscript chars and code pages") {
    const std::string_view utf8_source = "\xC2\xB2";
    const std::string_view windows1252_source = "\xB2";

    FirstTokenResult windows1252_encoded_as_windows1252 =
        firstToken(windows1252_source, SupportedCodePage::windows1252);
    EXPECT_EQ(LexError::InvalidDigitCharacterInNumberLiteral,
              windows1252_encoded_as_windows1252.err);

    FirstTokenResult utf8_encoded_as_windows1252 =
        firstToken(utf8_source, SupportedCodePage::windows1252);
    EXPECT_EQ(LexError::Ok, utf8_encoded_as_windows1252.err);
    expectToken(Token::Id::literal, 0, 2, 1, utf8_encoded_as_windows1252.token);

    FirstTokenResult utf8_encoded_as_utf8 = firstToken(utf8_source, SupportedCodePage::utf8);
    EXPECT_EQ(LexError::InvalidDigitCharacterInNumberLiteral, utf8_encoded_as_utf8.err);

    FirstTokenResult windows1252_encoded_as_utf8 =
        firstToken(windows1252_source, SupportedCodePage::utf8);
    EXPECT_EQ(LexError::Ok, windows1252_encoded_as_utf8.err);
    expectToken(Token::Id::literal, 0, 1, 1, windows1252_encoded_as_utf8.token);
}
