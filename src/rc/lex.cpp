#include "rc/lex.h"

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <optional>
#include <string_view>

#include "rc/errors.h"
#include "rc/literals.h"
#include "rc/source_mapping.h"

namespace rc {
namespace lex {

namespace {

std::string_view stripPrefix(std::string_view s, size_t n) {
    return s.substr(n);
}

bool isLineEnding(uint32_t c) {
    return c == '\r' || c == '\n';
}

bool isWhitespaceInStateStart(uint32_t c) {
    return c == ' ' || c == '\t' || (c >= 0x05 && c <= 0x08) || (c >= 0x0B && c <= 0x0C) ||
           (c >= 0x0E && c <= 0x1F);
}

bool isNumberLiteralTerminator(uint32_t c) {
    if (isWhitespaceInStateStart(c)) return true;
    switch (c) {
    case '\r':
    case '\n':
    case '"':
    case ',':
    case '{':
    case '}':
    case '+':
    case '-':
    case '|':
    case '&':
    case '~':
    case '(':
    case ')':
    case '\'':
    case ';':
    case '=':
        return true;
    default:
        return false;
    }
}

bool isLiteralOrWideTerminator(uint32_t c) {
    if (isWhitespaceInStateStart(c)) return true;
    switch (c) {
    case '\r':
    case '\n':
    case ',':
    case '{':
    case '}':
    case '+':
    case '-':
    case '|':
    case '&':
    case '~':
    case '(':
    case ')':
    case '\'':
    case ';':
    case '=':
        return true;
    default:
        return false;
    }
}

bool isLiteralTerminator(uint32_t c) {
    if (isWhitespaceInStateStart(c)) return true;
    switch (c) {
    case '\r':
    case '\n':
    case '"':
    case ',':
    case '{':
    case '}':
    case '+':
    case '-':
    case '|':
    case '&':
    case '~':
    case '(':
    case ')':
    case '\'':
    case ';':
    case '=':
        return true;
    default:
        return false;
    }
}

const char *tokenIdTagName(Token::Id id) {
    switch (id) {
    case Token::Id::literal: return "literal";
    case Token::Id::number: return "number";
    case Token::Id::quoted_ascii_string: return "quoted_ascii_string";
    case Token::Id::quoted_wide_string: return "quoted_wide_string";
    case Token::Id::operator_: return "operator";
    case Token::Id::begin: return "begin";
    case Token::Id::end: return "end";
    case Token::Id::comma: return "comma";
    case Token::Id::open_paren: return "open_paren";
    case Token::Id::close_paren: return "close_paren";
    case Token::Id::preprocessor_command: return "preprocessor_command";
    case Token::Id::invalid: return "invalid";
    case Token::Id::eof: return "eof";
    }
    return "";
}

/// Reproduces std.ascii.hexEscape with lower case.
void printHexEscape(std::string_view slice) {
    for (char ch : slice) {
        const uint8_t byte = static_cast<uint8_t>(ch);
        if (byte >= 0x20 && byte < 0x7F) {
            std::fputc(byte, stderr);
        } else {
            std::fprintf(stderr, "\\x%02x", byte);
        }
    }
}

/// Reproduces std.mem.startsWith.
bool memStartsWith(std::string_view haystack, std::string_view needle) {
    return haystack.substr(0, needle.size()) == needle;
}

/// Reproduces std.ascii.startsWithIgnoreCase.
bool asciiStartsWithIgnoreCase(std::string_view haystack, std::string_view needle) {
    if (haystack.size() < needle.size()) return false;
    return utils::asciiEqlIgnoreCase(haystack.substr(0, needle.size()), needle);
}

/// Increments line_number appropriately (handling line ending pairs) and returns the new line number.
size_t incrementLineNumber(Lexer &self) {
    (void)self.line_handler.incrementLineNumber(self.index);
    self.at_start_of_line = true;
    return self.line_handler.line_number;
}

/// Reproduces Lexer.checkForIllegalCodepoint.
LexError checkForIllegalCodepoint(Lexer &self, code_pages::Codepoint codepoint, bool in_string_literal) {
    LexError err = LexError::Ok;
    const uint32_t v = codepoint.value;
    switch (v) {
    case 0x00:
    case 0x1A:
    case 0x7F:
        err = LexError::IllegalByte;
        break;
    default:
        if (v >= 0x01 && v <= 0x04) {
            if (!in_string_literal) err = LexError::IllegalByteOutsideStringLiterals;
            else return LexError::Ok;
        } else if (v == '@' || v == '`') {
            if (!in_string_literal) err = LexError::IllegalByteOutsideStringLiterals;
            else return LexError::Ok;
        } else if (v == 0xFEFF) {
            err = LexError::IllegalByteOrderMark;
        } else if (v == 0xE000) {
            err = LexError::IllegalPrivateUseCharacter;
        } else if (v == 0x900 || v == 0xA00 || v == 0xA0D || v == 0x2000 || v == 0xD00 ||
                   v == 0xFFFE || v == 0xFFFF) {
            if (!in_string_literal) err = LexError::IllegalCodepointOutsideStringLiterals;
            else return LexError::Ok;
        } else {
            return LexError::Ok;
        }
        break;
    }
    Token context_token;
    context_token.id = Token::Id::invalid;
    context_token.start = self.index;
    context_token.end = self.index + codepoint.byte_len;
    context_token.line_number = self.line_handler.line_number;
    self.error_context_token = context_token;
    return err;
}

/// Reproduces Lexer.evaluatePreprocessorCommand.
LexError evaluatePreprocessorCommand(Lexer &self, size_t start, size_t end) {
    Token token;
    token.id = Token::Id::preprocessor_command;
    token.start = start;
    token.end = end;
    token.line_number = self.line_handler.line_number;
    const std::string_view full_command = self.buffer.substr(start, end - start);

    std::optional<code_pages::SupportedCodePage> parsed_code_page = std::nullopt;
    ParsePragmaCodePageError parse_err = parsePragmaCodePage(full_command, parsed_code_page);
    if (parse_err == ParsePragmaCodePageError::NotPragma ||
        parse_err == ParsePragmaCodePageError::NotCodePagePragma) {
        return LexError::Ok;
    }
    if (parse_err != ParsePragmaCodePageError::Ok) {
        self.error_context_token = token;
        switch (parse_err) {
        case ParsePragmaCodePageError::CodePagePragmaMissingLeftParen:
            return LexError::CodePagePragmaMissingLeftParen;
        case ParsePragmaCodePageError::CodePagePragmaMissingRightParen:
            return LexError::CodePagePragmaMissingRightParen;
        case ParsePragmaCodePageError::CodePagePragmaNotInteger:
            return LexError::CodePagePragmaNotInteger;
        case ParsePragmaCodePageError::CodePagePragmaOverflow:
            return LexError::CodePagePragmaOverflow;
        case ParsePragmaCodePageError::CodePagePragmaInvalidCodePage:
            return LexError::CodePagePragmaInvalidCodePage;
        case ParsePragmaCodePageError::CodePagePragmaUnsupportedCodePage:
            return LexError::CodePagePragmaUnsupportedCodePage;
        default:
            return LexError::CodePagePragmaNotInteger;
        }
    }
    const code_pages::SupportedCodePage code_page =
        parsed_code_page.has_value() ? *parsed_code_page : self.default_code_page;

    if (self.source_mappings != nullptr) {
        if (!self.source_mappings->isRootFile(token.line_number)) {
            self.error_context_token = token;
            return LexError::CodePagePragmaInIncludedFile;
        }
    }

    if (self.seen_pragma_code_pages < 3) self.seen_pragma_code_pages += 1;
    self.last_pragma_code_page_token = token;
    self.current_code_page = code_page;
    return LexError::Ok;
}

enum class ParseCodePageNumError { Ok, InvalidCharacter, Overflow };

/// Reproduces parseCodePageNum.
ParseCodePageNumError parseCodePageNum(std::string_view str, uint32_t &out) {
    uint32_t x = 0;
    for (char ch : str) {
        std::optional<uint8_t> digit = utils::charToDigit(ch, 10);
        if (!digit.has_value()) return ParseCodePageNumError::InvalidCharacter;
        if (x != 0) {
            const uint64_t mul = static_cast<uint64_t>(x) * 10;
            if (mul > std::numeric_limits<uint32_t>::max()) return ParseCodePageNumError::Overflow;
            x = static_cast<uint32_t>(mul);
        }
        const uint64_t add = static_cast<uint64_t>(x) + *digit;
        if (add > std::numeric_limits<uint32_t>::max()) return ParseCodePageNumError::Overflow;
        x = static_cast<uint32_t>(add);
    }
    out = x;
    return ParseCodePageNumError::Ok;
}

} // namespace

std::string_view Token::slice(std::string_view buffer) const {
    return buffer.substr(start, end - start);
}

size_t Token::calculateColumn(
    std::string_view source, size_t tab_columns, std::optional<size_t> maybe_line_start) const {
    const size_t line_start = maybe_line_start.has_value() ? *maybe_line_start : getLineStartForColumnCalc(source);

    size_t i = line_start;
    size_t column = 0;
    while (i < start) {
        column += literals::columnWidth(column, static_cast<uint8_t>(source[i]), tab_columns);
        i += 1;
    }
    return column;
}

size_t Token::getLineStartForColumnCalc(std::string_view source) const {
    size_t line_start = 0;
    if (start != 0) {
        size_t index = start - 1;
        while (true) {
            if (source[index] == '\n') {
                line_start = std::min(source.size() - 1, index + 1);
                break;
            }
            if (index != 0) {
                index -= 1;
            } else {
                break;
            }
        }
    }
    return line_start;
}

size_t Token::getLineStartForErrorDisplay(std::string_view source) const {
    size_t line_start = 0;
    if (start != 0) {
        size_t index = start - 1;
        while (true) {
            if (source[index] == '\r' || source[index] == '\n') {
                line_start = std::min(source.size() - 1, index + 1);
                break;
            }
            if (index != 0) {
                index -= 1;
            } else {
                break;
            }
        }
    }
    return line_start;
}

std::string_view Token::getLineForErrorDisplay(
    std::string_view source, std::optional<size_t> maybe_line_start) const {
    const size_t line_start = maybe_line_start.has_value() ? *maybe_line_start : getLineStartForErrorDisplay(source);

    size_t line_end = line_start;
    while (line_end < source.size() && source[line_end] != '\r' && source[line_end] != '\n') {
        line_end += 1;
    }
    return source.substr(line_start, line_end - line_start);
}

bool Token::isStringLiteral() const {
    return id == Id::quoted_ascii_string || id == Id::quoted_wide_string;
}

const char *nameForErrorDisplay(Token::Id self) {
    switch (self) {
    case Token::Id::literal: return "<literal>";
    case Token::Id::number: return "<number>";
    case Token::Id::quoted_ascii_string: return "<quoted ascii string>";
    case Token::Id::quoted_wide_string: return "<quoted wide string>";
    case Token::Id::operator_: return "<operator>";
    case Token::Id::begin: return "<'{' or BEGIN>";
    case Token::Id::end: return "<'}' or END>";
    case Token::Id::comma: return ",";
    case Token::Id::open_paren: return "(";
    case Token::Id::close_paren: return ")";
    case Token::Id::preprocessor_command: return "<preprocessor command>";
    case Token::Id::invalid:
        assert(false);
        return "";
    case Token::Id::eof: return "<eof>";
    }
    return "";
}

std::optional<size_t> LineHandler::maybeIncrementLineNumber(size_t cur_index) {
    const char c = buffer[cur_index];
    if (c == '\r' || c == '\n') {
        return incrementLineNumber(cur_index);
    }
    return std::nullopt;
}

std::optional<size_t> LineHandler::incrementLineNumber(size_t cur_index) {
    if (currentIndexFormsLineEndingPair(cur_index)) {
        last_line_ending_index = std::nullopt;
        return std::nullopt;
    } else {
        line_number += 1;
        last_line_ending_index = cur_index;
        return line_number;
    }
}

bool LineHandler::currentIndexFormsLineEndingPair(size_t cur_index) const {
    if (!last_line_ending_index.has_value()) return false;
    assert(cur_index >= 1);
    if (*last_line_ending_index != cur_index - 1) return false;

    const char cur_line_ending = buffer[cur_index];
    const char last_line_ending = buffer[*last_line_ending_index];

    assert(cur_line_ending == '\r' || cur_line_ending == '\n');
    assert(last_line_ending == '\r' || last_line_ending == '\n');

    if (last_line_ending == cur_line_ending) return false;
    return true;
}

Lexer Lexer::init(std::string_view buffer_, LexerOptions options) {
    Lexer self;
    self.buffer = buffer_;
    self.index = 0;
    self.line_handler.line_number = 1;
    self.line_handler.buffer = buffer_;
    self.line_handler.last_line_ending_index = std::nullopt;
    self.at_start_of_line = true;
    self.error_context_token = std::nullopt;
    self.current_code_page = options.default_code_page;
    self.default_code_page = options.default_code_page;
    self.source_mappings = options.source_mappings;
    self.max_string_literal_codepoints = options.max_string_literal_codepoints;
    self.seen_pragma_code_pages = 0;
    self.last_pragma_code_page_token = std::nullopt;
    return self;
}

void Lexer::dump(const Token *token) const {
    std::fprintf(stderr, "%s:%zu: ", tokenIdTagName(token->id), token->line_number);
    printHexEscape(token->slice(buffer));
    std::fprintf(stderr, "\n");
}

LexError Lexer::next(LexMethod method, Token &out) {
    switch (method) {
    case LexMethod::whitespace_delimiter_only: return nextWhitespaceDelimeterOnly(out);
    case LexMethod::normal: return nextNormal(out);
    case LexMethod::normal_expect_operator: return nextNormalWithContext(Context::expect_operator, out);
    }
    return LexError::Ok;
}

LexError Lexer::nextWhitespaceDelimeterOnly(Token &out) {
    const size_t start_index = index;
    Token result;
    result.id = Token::Id::eof;
    result.start = start_index;
    result.end = 0;
    result.line_number = line_handler.line_number;
    enum class StateWhitespaceDelimiterOnly { start, literal, preprocessor, semicolon };
    StateWhitespaceDelimiterOnly state = StateWhitespaceDelimiterOnly::start;
    bool break_loop = false;

    while (true) {
        std::optional<code_pages::Codepoint> codepoint_opt =
            code_pages::codepointAt(current_code_page, index, buffer);
        if (!codepoint_opt.has_value()) {
            // got EOF
            switch (state) {
            case StateWhitespaceDelimiterOnly::start:
                break;
            case StateWhitespaceDelimiterOnly::semicolon:
                result.start = index;
                break;
            case StateWhitespaceDelimiterOnly::literal:
                result.id = Token::Id::literal;
                break;
            case StateWhitespaceDelimiterOnly::preprocessor: {
                LexError err = evaluatePreprocessorCommand(*this, result.start, index);
                if (err != LexError::Ok) return err;
                result.start = index;
                break;
            }
            }
            break;
        }
        const code_pages::Codepoint codepoint = *codepoint_opt;
        const uint32_t c = codepoint.value;
        LexError err = checkForIllegalCodepoint(*this, codepoint, false);
        if (err != LexError::Ok) return err;
        break_loop = false;
        switch (state) {
        case StateWhitespaceDelimiterOnly::start:
            if (c == '\r' || c == '\n') {
                result.start = index + 1;
                result.line_number = incrementLineNumber(*this);
            } else if (isWhitespaceInStateStart(c)) {
                result.start = index + 1;
            } else if (c == 0xA0) {
                if (at_start_of_line) {
                    result.start = index + codepoint.byte_len;
                } else {
                    state = StateWhitespaceDelimiterOnly::literal;
                    at_start_of_line = false;
                }
            } else if (c == '#') {
                if (at_start_of_line) {
                    state = StateWhitespaceDelimiterOnly::preprocessor;
                } else {
                    state = StateWhitespaceDelimiterOnly::literal;
                }
                at_start_of_line = false;
            } else if (c == ';') {
                state = StateWhitespaceDelimiterOnly::semicolon;
                at_start_of_line = false;
            } else {
                state = StateWhitespaceDelimiterOnly::literal;
                at_start_of_line = false;
            }
            break;
        case StateWhitespaceDelimiterOnly::literal:
            if (isLineEnding(c) || isWhitespaceInStateStart(c)) {
                result.id = Token::Id::literal;
                break_loop = true;
            }
            break;
        case StateWhitespaceDelimiterOnly::preprocessor:
            if (c == '\r' || c == '\n') {
                LexError eval_err = evaluatePreprocessorCommand(*this, result.start, index);
                if (eval_err != LexError::Ok) return eval_err;
                result.start = index + 1;
                state = StateWhitespaceDelimiterOnly::start;
                result.line_number = incrementLineNumber(*this);
            }
            break;
        case StateWhitespaceDelimiterOnly::semicolon:
            if (c == '\r' || c == '\n') {
                result.start = index + 1;
                state = StateWhitespaceDelimiterOnly::start;
                result.line_number = incrementLineNumber(*this);
            }
            break;
        }
        if (break_loop) break;
        index += codepoint.byte_len;
    }

    result.end = index;
    assert(result.id != Token::Id::eof || result.start == result.end);
    out = result;
    return LexError::Ok;
}

LexError Lexer::nextNormal(Token &out) {
    return nextNormalWithContext(Context::any, out);
}

LexError Lexer::nextNormalWithContext(Context context, Token &out) {
    const size_t start_index = index;
    Token result;
    result.id = Token::Id::eof;
    result.start = start_index;
    result.end = 0;
    result.line_number = line_handler.line_number;
    enum class StateNormal {
        start,
        literal_or_quoted_wide_string,
        quoted_ascii_string,
        quoted_wide_string,
        quoted_ascii_string_escape,
        quoted_wide_string_escape,
        quoted_ascii_string_maybe_end,
        quoted_wide_string_maybe_end,
        literal,
        number_literal,
        preprocessor,
        semicolon,
        e,
        en,
        b,
        be,
        beg,
        begi,
    };
    StateNormal state = StateNormal::start;
    bool break_loop = false;

    size_t string_literal_length = 0;
    size_t string_literal_column = 0;
    bool string_literal_collapsing_whitespace = false;
    bool still_could_have_exponent = true;
    std::optional<size_t> exponent_index = std::nullopt;

    while (true) {
        std::optional<code_pages::Codepoint> codepoint_opt =
            code_pages::codepointAt(current_code_page, index, buffer);
        if (!codepoint_opt.has_value()) {
            // got EOF
            switch (state) {
            case StateNormal::start:
                break;
            case StateNormal::semicolon:
                result.start = index;
                break;
            case StateNormal::literal_or_quoted_wide_string:
            case StateNormal::literal:
            case StateNormal::e:
            case StateNormal::en:
            case StateNormal::b:
            case StateNormal::be:
            case StateNormal::beg:
            case StateNormal::begi:
                result.id = Token::Id::literal;
                break;
            case StateNormal::preprocessor: {
                LexError err = evaluatePreprocessorCommand(*this, result.start, index);
                if (err != LexError::Ok) return err;
                result.start = index;
                break;
            }
            case StateNormal::number_literal:
                result.id = Token::Id::number;
                break;
            case StateNormal::quoted_ascii_string_maybe_end:
            case StateNormal::quoted_wide_string_maybe_end:
                result.id = (state == StateNormal::quoted_ascii_string_maybe_end)
                    ? Token::Id::quoted_ascii_string
                    : Token::Id::quoted_wide_string;
                break;
            case StateNormal::quoted_ascii_string:
            case StateNormal::quoted_wide_string:
            case StateNormal::quoted_ascii_string_escape:
            case StateNormal::quoted_wide_string_escape: {
                Token context_token;
                context_token.id = Token::Id::eof;
                context_token.start = index;
                context_token.end = index;
                context_token.line_number = line_handler.line_number;
                error_context_token = context_token;
                return LexError::UnfinishedStringLiteral;
            }
            }
            break;
        }
        const code_pages::Codepoint codepoint = *codepoint_opt;
        const uint32_t c = codepoint.value;
        bool in_string_literal = false;
        switch (state) {
        case StateNormal::quoted_ascii_string:
        case StateNormal::quoted_wide_string:
        case StateNormal::quoted_ascii_string_escape:
        case StateNormal::quoted_wide_string_escape:
        case StateNormal::quoted_ascii_string_maybe_end:
        case StateNormal::quoted_wide_string_maybe_end:
            in_string_literal = result.line_number == line_handler.line_number;
            break;
        default:
            in_string_literal = false;
            break;
        }
        LexError illegal_err = checkForIllegalCodepoint(*this, codepoint, in_string_literal);
        if (illegal_err != LexError::Ok) return illegal_err;
        break_loop = false;
        switch (state) {
        case StateNormal::start:
            if (c == '\r' || c == '\n') {
                result.start = index + 1;
                result.line_number = incrementLineNumber(*this);
            } else if (isWhitespaceInStateStart(c)) {
                result.start = index + 1;
            } else if (c == 0xA0) {
                if (at_start_of_line) {
                    result.start = index + codepoint.byte_len;
                } else {
                    state = StateNormal::literal;
                    at_start_of_line = false;
                }
            } else if (c == 'L' || c == 'l') {
                state = StateNormal::literal_or_quoted_wide_string;
                at_start_of_line = false;
            } else if (c == 'E' || c == 'e') {
                state = StateNormal::e;
                at_start_of_line = false;
            } else if (c == 'B' || c == 'b') {
                state = StateNormal::b;
                at_start_of_line = false;
            } else if (c == '"') {
                state = StateNormal::quoted_ascii_string;
                at_start_of_line = false;
                string_literal_collapsing_whitespace = false;
                string_literal_length = 0;

                Token dummy_token;
                dummy_token.start = index;
                dummy_token.end = index;
                dummy_token.line_number = line_handler.line_number;
                dummy_token.id = Token::Id::invalid;
                string_literal_column = dummy_token.calculateColumn(buffer, 8, std::nullopt);
            } else if (c == '+' || c == '&' || c == '|') {
                index += 1;
                result.id = Token::Id::operator_;
                at_start_of_line = false;
                break_loop = true;
            } else if (c == '-') {
                if (context == Context::expect_operator) {
                    index += 1;
                    result.id = Token::Id::operator_;
                    at_start_of_line = false;
                    break_loop = true;
                } else {
                    state = StateNormal::number_literal;
                    still_could_have_exponent = true;
                    exponent_index = std::nullopt;
                    at_start_of_line = false;
                }
            } else if ((c >= '0' && c <= '9') || c == '~') {
                state = StateNormal::number_literal;
                still_could_have_exponent = true;
                exponent_index = std::nullopt;
                at_start_of_line = false;
            } else if (c == '#') {
                if (at_start_of_line) {
                    state = StateNormal::preprocessor;
                } else {
                    state = StateNormal::literal;
                }
                at_start_of_line = false;
            } else if (c == ';') {
                state = StateNormal::semicolon;
                at_start_of_line = false;
            } else if (c == '{' || c == '}') {
                index += 1;
                result.id = (c == '{') ? Token::Id::begin : Token::Id::end;
                at_start_of_line = false;
                break_loop = true;
            } else if (c == '(' || c == ')') {
                index += 1;
                result.id = (c == '(') ? Token::Id::open_paren : Token::Id::close_paren;
                at_start_of_line = false;
                break_loop = true;
            } else if (c == ',') {
                index += 1;
                result.id = Token::Id::comma;
                at_start_of_line = false;
                break_loop = true;
            } else {
                if (utils::isNonAsciiDigit(c)) {
                    Token context_token;
                    context_token.id = Token::Id::number;
                    context_token.start = result.start;
                    context_token.end = index + 1;
                    context_token.line_number = line_handler.line_number;
                    error_context_token = context_token;
                    return LexError::InvalidDigitCharacterInNumberLiteral;
                }
                state = StateNormal::literal;
                at_start_of_line = false;
            }
            break;
        case StateNormal::preprocessor:
            if (c == '\r' || c == '\n') {
                LexError err = evaluatePreprocessorCommand(*this, result.start, index);
                if (err != LexError::Ok) return err;
                result.start = index + 1;
                state = StateNormal::start;
                result.line_number = incrementLineNumber(*this);
            }
            break;
        case StateNormal::semicolon:
            if (c == '\r' || c == '\n') {
                result.start = index + 1;
                state = StateNormal::start;
                result.line_number = incrementLineNumber(*this);
            }
            break;
        case StateNormal::number_literal:
            if (isNumberLiteralTerminator(c)) {
                result.id = Token::Id::number;
                break_loop = true;
            } else if (c >= '0' && c <= '9') {
                if (exponent_index.has_value()) {
                    if (index - 1 == *exponent_index) {
                        Token context_token;
                        context_token.id = Token::Id::number;
                        context_token.start = result.start;
                        context_token.end = index + 1;
                        context_token.line_number = line_handler.line_number;
                        error_context_token = context_token;
                        return LexError::InvalidNumberWithExponent;
                    }
                }
            } else if (c == 'e' || c == 'E') {
                if (still_could_have_exponent) {
                    exponent_index = index;
                    still_could_have_exponent = false;
                }
            } else {
                if (utils::isNonAsciiDigit(c)) {
                    Token context_token;
                    context_token.id = Token::Id::number;
                    context_token.start = result.start;
                    context_token.end = index + 1;
                    context_token.line_number = line_handler.line_number;
                    error_context_token = context_token;
                    return LexError::InvalidDigitCharacterInNumberLiteral;
                }
                still_could_have_exponent = false;
            }
            break;
        case StateNormal::literal_or_quoted_wide_string:
            if (isLiteralOrWideTerminator(c)) {
                result.id = Token::Id::literal;
                break_loop = true;
            } else if (c == '"') {
                state = StateNormal::quoted_wide_string;
                string_literal_collapsing_whitespace = false;
                string_literal_length = 0;

                Token dummy_token;
                dummy_token.start = index;
                dummy_token.end = index;
                dummy_token.line_number = line_handler.line_number;
                dummy_token.id = Token::Id::invalid;
                string_literal_column = dummy_token.calculateColumn(buffer, 8, std::nullopt);
            } else {
                state = StateNormal::literal;
            }
            break;
        case StateNormal::literal:
            if (isLiteralTerminator(c)) {
                result.id = Token::Id::literal;
                break_loop = true;
            }
            break;
        case StateNormal::e:
            if (c == 'N' || c == 'n') {
                state = StateNormal::en;
            } else {
                state = StateNormal::literal;
                index -= 1;
            }
            break;
        case StateNormal::en:
            if (c == 'D' || c == 'd') {
                result.id = Token::Id::end;
                index += 1;
                break_loop = true;
            } else {
                state = StateNormal::literal;
                index -= 1;
            }
            break;
        case StateNormal::b:
            if (c == 'E' || c == 'e') {
                state = StateNormal::be;
            } else {
                state = StateNormal::literal;
                index -= 1;
            }
            break;
        case StateNormal::be:
            if (c == 'G' || c == 'g') {
                state = StateNormal::beg;
            } else {
                state = StateNormal::literal;
                index -= 1;
            }
            break;
        case StateNormal::beg:
            if (c == 'I' || c == 'i') {
                state = StateNormal::begi;
            } else {
                state = StateNormal::literal;
                index -= 1;
            }
            break;
        case StateNormal::begi:
            if (c == 'N' || c == 'n') {
                result.id = Token::Id::begin;
                index += 1;
                break_loop = true;
            } else {
                state = StateNormal::literal;
                index -= 1;
            }
            break;
        case StateNormal::quoted_ascii_string:
        case StateNormal::quoted_wide_string:
            if (c == '"') {
                string_literal_column += 1;
                state = (state == StateNormal::quoted_ascii_string)
                    ? StateNormal::quoted_ascii_string_maybe_end
                    : StateNormal::quoted_wide_string_maybe_end;
            } else if (c == '\\') {
                string_literal_length += 1;
                string_literal_column += 1;
                state = (state == StateNormal::quoted_ascii_string)
                    ? StateNormal::quoted_ascii_string_escape
                    : StateNormal::quoted_wide_string_escape;
            } else if (c == '\r') {
                string_literal_column = 0;
                (void)incrementLineNumber(*this);
            } else if (c == '\n') {
                string_literal_column = 0;
                if (!string_literal_collapsing_whitespace) {
                    string_literal_length += 2;
                    string_literal_collapsing_whitespace = true;
                }
                (void)incrementLineNumber(*this);
            } else if (c == '\t' || c == ' ' || c == 0x0b || c == 0x0c) {
                if (!string_literal_collapsing_whitespace) {
                    const size_t width =
                        literals::columnWidth(string_literal_column, static_cast<uint8_t>(c), 8);
                    string_literal_length += width;
                    string_literal_column += width;
                }
            } else {
                string_literal_collapsing_whitespace = false;
                string_literal_length += 1;
                string_literal_column += 1;
            }
            break;
        case StateNormal::quoted_ascii_string_escape:
        case StateNormal::quoted_wide_string_escape:
            if (c == '"') {
                Token context_token;
                context_token.id = Token::Id::invalid;
                context_token.start = index - 1;
                context_token.end = index + 1;
                context_token.line_number = line_handler.line_number;
                error_context_token = context_token;
                return LexError::FoundCStyleEscapedQuote;
            } else {
                string_literal_length += 1;
                string_literal_column += 1;
                state = (state == StateNormal::quoted_ascii_string_escape)
                    ? StateNormal::quoted_ascii_string
                    : StateNormal::quoted_wide_string;
            }
            break;
        case StateNormal::quoted_ascii_string_maybe_end:
        case StateNormal::quoted_wide_string_maybe_end:
            if (c == '"') {
                state = (state == StateNormal::quoted_ascii_string_maybe_end)
                    ? StateNormal::quoted_ascii_string
                    : StateNormal::quoted_wide_string;
                string_literal_length += 1;
                string_literal_column += 1;
            } else {
                result.id = (state == StateNormal::quoted_ascii_string_maybe_end)
                    ? Token::Id::quoted_ascii_string
                    : Token::Id::quoted_wide_string;
                break_loop = true;
            }
            break;
        }
        if (break_loop) break;
        index += codepoint.byte_len;
    }

    result.end = index;

    if (result.id == Token::Id::quoted_ascii_string || result.id == Token::Id::quoted_wide_string) {
        if (string_literal_length > max_string_literal_codepoints) {
            error_context_token = result;
            return LexError::StringLiteralTooLong;
        }
    }

    assert(result.id != Token::Id::eof || result.start == result.end);
    out = result;
    return LexError::Ok;
}

errors::ErrorDetails Lexer::getErrorDetails(LexError lex_err) const {
    if (lex_err == LexError::StringLiteralTooLong) {
        errors::ErrorDetails details;
        details.err = errors::ErrorDetails::Error::string_literal_too_long;
        details.code_page = current_code_page;
        details.token = error_context_token.value();
        details.extra.number = max_string_literal_codepoints;
        return details;
    }
    errors::ErrorDetails details;
    switch (lex_err) {
    case LexError::UnfinishedStringLiteral:
        details.err = errors::ErrorDetails::Error::unfinished_string_literal;
        break;
    case LexError::StringLiteralTooLong:
        break;
    case LexError::InvalidNumberWithExponent:
        details.err = errors::ErrorDetails::Error::invalid_number_with_exponent;
        break;
    case LexError::InvalidDigitCharacterInNumberLiteral:
        details.err = errors::ErrorDetails::Error::invalid_digit_character_in_number_literal;
        break;
    case LexError::IllegalByte:
        details.err = errors::ErrorDetails::Error::illegal_byte;
        break;
    case LexError::IllegalByteOutsideStringLiterals:
        details.err = errors::ErrorDetails::Error::illegal_byte_outside_string_literals;
        break;
    case LexError::IllegalCodepointOutsideStringLiterals:
        details.err = errors::ErrorDetails::Error::illegal_codepoint_outside_string_literals;
        break;
    case LexError::IllegalByteOrderMark:
        details.err = errors::ErrorDetails::Error::illegal_byte_order_mark;
        break;
    case LexError::IllegalPrivateUseCharacter:
        details.err = errors::ErrorDetails::Error::illegal_private_use_character;
        break;
    case LexError::FoundCStyleEscapedQuote:
        details.err = errors::ErrorDetails::Error::found_c_style_escaped_quote;
        break;
    case LexError::CodePagePragmaMissingLeftParen:
        details.err = errors::ErrorDetails::Error::code_page_pragma_missing_left_paren;
        break;
    case LexError::CodePagePragmaMissingRightParen:
        details.err = errors::ErrorDetails::Error::code_page_pragma_missing_right_paren;
        break;
    case LexError::CodePagePragmaInvalidCodePage:
        details.err = errors::ErrorDetails::Error::code_page_pragma_invalid_code_page;
        break;
    case LexError::CodePagePragmaNotInteger:
        details.err = errors::ErrorDetails::Error::code_page_pragma_not_integer;
        break;
    case LexError::CodePagePragmaOverflow:
        details.err = errors::ErrorDetails::Error::code_page_pragma_overflow;
        break;
    case LexError::CodePagePragmaUnsupportedCodePage:
        details.err = errors::ErrorDetails::Error::code_page_pragma_unsupported_code_page;
        break;
    case LexError::CodePagePragmaInIncludedFile:
        details.err = errors::ErrorDetails::Error::code_page_pragma_in_included_file;
        break;
    case LexError::Ok:
        break;
    }
    details.code_page = current_code_page;
    details.token = error_context_token.value();
    return details;
}

ParsePragmaCodePageError parsePragmaCodePage(
    std::string_view full_command, std::optional<code_pages::SupportedCodePage> &out) {
    out = std::nullopt;
    std::string_view command = full_command;

    const std::string_view expected_directive = "#pragma";
    if (!memStartsWith(command, expected_directive)) return ParsePragmaCodePageError::NotPragma;
    command = stripPrefix(command, expected_directive.size());

    if (command.size() == 0 || !utils::asciiIsWhitespace(static_cast<uint8_t>(command[0]))) {
        return ParsePragmaCodePageError::NotCodePagePragma;
    }
    while (command.size() > 0 && utils::asciiIsWhitespace(static_cast<uint8_t>(command[0]))) {
        command = stripPrefix(command, 1);
    }

    const std::string_view expected_extension = "code_page";
    if (!asciiStartsWithIgnoreCase(command, expected_extension)) {
        return ParsePragmaCodePageError::NotCodePagePragma;
    }
    command = stripPrefix(command, expected_extension.size());

    while (command.size() > 0 && utils::asciiIsWhitespace(static_cast<uint8_t>(command[0]))) {
        command = stripPrefix(command, 1);
    }

    if (command.size() == 0 || command[0] != '(') {
        return ParsePragmaCodePageError::CodePagePragmaMissingLeftParen;
    }
    command = stripPrefix(command, 1);

    while (command.size() > 0 && utils::asciiIsWhitespace(static_cast<uint8_t>(command[0]))) {
        command = stripPrefix(command, 1);
    }

    const std::string_view num_str_base = command;
    size_t num_len = 0;
    while (command.size() > 0 && command[0] != ')' &&
           !utils::asciiIsWhitespace(static_cast<uint8_t>(command[0]))) {
        command = stripPrefix(command, 1);
        num_len += 1;
    }
    const std::string_view num_str = num_str_base.substr(0, num_len);

    if (num_len == 0) {
        return ParsePragmaCodePageError::CodePagePragmaNotInteger;
    }

    while (command.size() > 0 && utils::asciiIsWhitespace(static_cast<uint8_t>(command[0]))) {
        command = stripPrefix(command, 1);
    }

    if (command.size() == 0 || command[0] != ')') {
        return ParsePragmaCodePageError::CodePagePragmaMissingRightParen;
    }

    if (utils::asciiEqlIgnoreCase("DEFAULT", num_str)) {
        out = std::nullopt;
        return ParsePragmaCodePageError::Ok;
    }

    uint32_t num = 0;
    ParseCodePageNumError num_err = parseCodePageNum(num_str, num);
    switch (num_err) {
    case ParseCodePageNumError::InvalidCharacter:
        return ParsePragmaCodePageError::CodePagePragmaNotInteger;
    case ParseCodePageNumError::Overflow:
        return ParsePragmaCodePageError::CodePagePragmaOverflow;
    case ParseCodePageNumError::Ok:
        break;
    }

    if (num_str[0] == '0' && num != 0) {
        return ParsePragmaCodePageError::CodePagePragmaInvalidCodePage;
    } else if (num == 0) {
        return ParsePragmaCodePageError::CodePagePragmaNotInteger;
    }
    if (num > std::numeric_limits<uint16_t>::max()) {
        return ParsePragmaCodePageError::CodePagePragmaInvalidCodePage;
    }

    code_pages::SupportedCodePage code_page = code_pages::SupportedCodePage::windows1252;
    code_pages::GetByIdentifierEnsureSupportedError cp_err =
        code_pages::getByIdentifierEnsureSupported(static_cast<uint16_t>(num), code_page);
    switch (cp_err) {
    case code_pages::GetByIdentifierEnsureSupportedError::InvalidCodePage:
        return ParsePragmaCodePageError::CodePagePragmaInvalidCodePage;
    case code_pages::GetByIdentifierEnsureSupportedError::UnsupportedCodePage:
        return ParsePragmaCodePageError::CodePagePragmaUnsupportedCodePage;
    case code_pages::GetByIdentifierEnsureSupportedError::Ok:
        break;
    }
    out = code_page;
    return ParsePragmaCodePageError::Ok;
}

} // namespace lex
} // namespace rc
