#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

#include "rc/code_pages.h"
#include "rc/utils.h"

namespace rc {
namespace utils {
struct Dir {};
struct File {};
} // namespace utils
namespace source_mapping {
struct SourceMappings;
}
namespace errors {
struct ErrorDetails;
}

namespace lex {

constexpr uint16_t default_max_string_literal_codepoints = 4097;

struct Token {
    enum class Id {
        literal,
        number,
        quoted_ascii_string,
        quoted_wide_string,
        operator_,
        begin,
        end,
        comma,
        open_paren,
        close_paren,
        preprocessor_command,
        invalid,
        eof,
    };

    Id id;
    size_t start;
    size_t end;
    size_t line_number;

    std::string_view slice(std::string_view buffer) const;
    size_t calculateColumn(std::string_view source, size_t tab_columns, std::optional<size_t> maybe_line_start) const;
    size_t getLineStartForColumnCalc(std::string_view source) const;
    size_t getLineStartForErrorDisplay(std::string_view source) const;
    std::string_view getLineForErrorDisplay(std::string_view source, std::optional<size_t> maybe_line_start) const;
    bool isStringLiteral() const;
};

const char *nameForErrorDisplay(Token::Id self);

struct LineHandler {
    size_t line_number = 1;
    std::string_view buffer;
    std::optional<size_t> last_line_ending_index = std::nullopt;

    std::optional<size_t> maybeIncrementLineNumber(size_t cur_index);
    std::optional<size_t> incrementLineNumber(size_t cur_index);
    bool currentIndexFormsLineEndingPair(size_t cur_index) const;
};

enum class LexError {
    Ok,
    UnfinishedStringLiteral,
    StringLiteralTooLong,
    InvalidNumberWithExponent,
    InvalidDigitCharacterInNumberLiteral,
    IllegalByte,
    IllegalByteOutsideStringLiterals,
    IllegalCodepointOutsideStringLiterals,
    IllegalByteOrderMark,
    IllegalPrivateUseCharacter,
    FoundCStyleEscapedQuote,
    CodePagePragmaMissingLeftParen,
    CodePagePragmaMissingRightParen,
    CodePagePragmaInvalidCodePage,
    CodePagePragmaNotInteger,
    CodePagePragmaOverflow,
    CodePagePragmaUnsupportedCodePage,
    CodePagePragmaInIncludedFile,
};

struct Lexer {
    using Error = LexError;

    struct LexerOptions {
        code_pages::SupportedCodePage default_code_page = code_pages::SupportedCodePage::windows1252;
        source_mapping::SourceMappings *source_mappings = nullptr;
        uint16_t max_string_literal_codepoints = default_max_string_literal_codepoints;
    };

    enum class LexMethod {
        whitespace_delimiter_only,
        normal,
        normal_expect_operator,
    };

    enum class Context : uint8_t {
        expect_operator,
        any,
    };

    std::string_view buffer;
    size_t index;
    LineHandler line_handler;
    bool at_start_of_line = true;
    std::optional<Token> error_context_token = std::nullopt;
    code_pages::SupportedCodePage current_code_page;
    code_pages::SupportedCodePage default_code_page;
    source_mapping::SourceMappings *source_mappings;
    uint16_t max_string_literal_codepoints;
    uint8_t seen_pragma_code_pages = 0;
    std::optional<Token> last_pragma_code_page_token = std::nullopt;

    static Lexer init(std::string_view buffer, LexerOptions options);
    void dump(const Token *token) const;
    LexError next(LexMethod method, Token &out);
    LexError nextWhitespaceDelimeterOnly(Token &out);
    LexError nextNormal(Token &out);
    LexError nextNormalWithContext(Context context, Token &out);
    errors::ErrorDetails getErrorDetails(LexError lex_err) const;
};

enum class ParsePragmaCodePageError {
    Ok,
    NotPragma,
    NotCodePagePragma,
    CodePagePragmaMissingLeftParen,
    CodePagePragmaMissingRightParen,
    CodePagePragmaNotInteger,
    CodePagePragmaOverflow,
    CodePagePragmaInvalidCodePage,
    CodePagePragmaUnsupportedCodePage,
};

ParsePragmaCodePageError parsePragmaCodePage(
    std::string_view full_command, std::optional<code_pages::SupportedCodePage> &out);

} // namespace lex
} // namespace rc
