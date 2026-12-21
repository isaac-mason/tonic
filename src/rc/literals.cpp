#include "rc/literals.h"

#include <cassert>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "rc/errors.h"
#include "rc/utils.h"
#include "rc/windows1252.h"

namespace rc {
namespace literals {

namespace {

literals::AllocatorError mapAllocatorError(errors::AllocatorError err) {
    switch (err) {
    case errors::AllocatorError::Ok: return literals::AllocatorError::Ok;
    case errors::AllocatorError::OutOfMemory: return literals::AllocatorError::OutOfMemory;
    }
    return literals::AllocatorError::OutOfMemory;
}

/// Reproduces the loop iteration `defer` that updates the column in IterativeStringParser.nextUnchecked.
struct ColumnGuard {
    IterativeStringParser *self;
    uint32_t c;
    code_pages::Codepoint codepoint;
    bool *backtrack;

    ~ColumnGuard() {
        if (!*backtrack) {
            if (c == '\t') {
                self->column += columnsUntilTabStop(self->column, 8);
            } else {
                self->column += codepoint.byte_len;
            }
        }
    }
};

void appendLittleU16(std::u16string &buf, uint16_t value) {
    buf.push_back(static_cast<char16_t>(utils::littleToNative<uint16_t>(value)));
}

} // namespace

bool isValidNumberDataLiteral(std::string_view str) {
    if (str.size() == 0) return false;
    switch (str[0]) {
    case '~':
    case '-':
        return true;
    default:
        if (str[0] >= '0' && str[0] <= '9') return true;
        return false;
    }
}

IterativeStringParser IterativeStringParser::init(SourceBytes bytes, StringParseOptions options) {
    const StringType declared_string_type =
        (bytes.slice[0] == 'L' || bytes.slice[0] == 'l') ? StringType::wide : StringType::ascii;
    std::string_view source = bytes.slice.substr(1, bytes.slice.size() - 2);
    size_t column = options.start_column + 1;
    if (declared_string_type == StringType::wide) {
        source = source.substr(1);
        column += 1;
    }
    IterativeStringParser result;
    result.source = source;
    result.code_page = bytes.code_page;
    result.declared_string_type = declared_string_type;
    result.column = column;
    result.diagnostics = options.diagnostics;
    return result;
}

AllocatorError IterativeStringParser::next(std::optional<ParsedCodepoint> &out) {
    AllocatorError err = nextUnchecked(out);
    if (err != AllocatorError::Ok) return err;
    if (diagnostics != std::nullopt && out.has_value() && !out->from_escaped_integer) {
        switch (out->codepoint) {
        case 0x0900:
        case 0x0A00:
        case 0x0A0D:
        case 0x2000:
        case 0x0D00: {
            const errors::ErrorDetails::Error err_kind =
                (out->codepoint == 0xD00)
                    ? errors::ErrorDetails::Error::rc_would_miscompile_codepoint_skip
                    : errors::ErrorDetails::Error::rc_would_miscompile_codepoint_whitespace;
            errors::ErrorDetails details;
            details.err = err_kind;
            details.type = errors::ErrorDetails::Type::warning;
            details.code_page = code_page;
            details.token = diagnostics->token;
            details.extra.number = out->codepoint;
            AllocatorError append_err = mapAllocatorError(diagnostics->diagnostics->append(details));
            if (append_err != AllocatorError::Ok) return append_err;
            break;
        }
        case 0xFFFE:
        case 0xFFFF: {
            errors::ErrorDetails details;
            details.err = errors::ErrorDetails::Error::rc_would_miscompile_codepoint_bom;
            details.type = errors::ErrorDetails::Type::warning;
            details.code_page = code_page;
            details.token = diagnostics->token;
            details.extra.number = out->codepoint;
            AllocatorError append_err = mapAllocatorError(diagnostics->diagnostics->append(details));
            if (append_err != AllocatorError::Ok) return append_err;

            errors::ErrorDetails note;
            note.err = errors::ErrorDetails::Error::rc_would_miscompile_codepoint_bom;
            note.type = errors::ErrorDetails::Type::note;
            note.code_page = code_page;
            note.token = diagnostics->token;
            note.print_source_line = false;
            note.extra.number = out->codepoint;
            append_err = mapAllocatorError(diagnostics->diagnostics->append(note));
            if (append_err != AllocatorError::Ok) return append_err;
            break;
        }
        default:
            break;
        }
    }
    return AllocatorError::Ok;
}

AllocatorError IterativeStringParser::nextUnchecked(std::optional<ParsedCodepoint> &out) {
    out = std::nullopt;
    if (num_pending_spaces > 0) {
        assert(pending_codepoint == std::nullopt);
        num_pending_spaces -= 1;
        ParsedCodepoint parsed;
        parsed.codepoint = ' ';
        out = parsed;
        return AllocatorError::Ok;
    }
    if (pending_codepoint.has_value()) {
        ParsedCodepoint parsed;
        parsed.codepoint = *pending_codepoint;
        pending_codepoint = std::nullopt;
        out = parsed;
        return AllocatorError::Ok;
    }
    if (index >= source.size()) return AllocatorError::Ok;

    enum class State {
        normal,
        quote,
        newline,
        escaped,
        escaped_cr,
        escaped_newlines,
        escaped_octal,
        escaped_hex,
    };

    State state = State::normal;
    uint16_t string_escape_n = 0;
    uint8_t string_escape_i = 0;
    const uint8_t max_octal_escape_digits = (declared_string_type == StringType::ascii) ? 3 : 7;
    const uint8_t max_hex_escape_digits = (declared_string_type == StringType::ascii) ? 2 : 4;

    bool backtrack = false;
    while (true) {
        std::optional<code_pages::Codepoint> codepoint_opt = code_pages::codepointAt(code_page, index, source);
        if (!codepoint_opt.has_value()) break;
        const code_pages::Codepoint codepoint = *codepoint_opt;
        backtrack = false;
        const uint32_t c = codepoint.value;
        ColumnGuard guard{this, c, codepoint, &backtrack};

        switch (state) {
        case State::normal:
            switch (c) {
            case '\\':
                state = State::escaped;
                break;
            case '"':
                state = State::quote;
                break;
            case '\r':
                break;
            case '\n':
                state = State::newline;
                break;
            case '\t': {
                if (diagnostics != std::nullopt && !seen_tab) {
                    errors::ErrorDetails warning;
                    warning.err = errors::ErrorDetails::Error::tab_converted_to_spaces;
                    warning.type = errors::ErrorDetails::Type::warning;
                    warning.code_page = code_page;
                    warning.token = diagnostics->token;
                    AllocatorError err = mapAllocatorError(diagnostics->diagnostics->append(warning));
                    if (err != AllocatorError::Ok) return err;

                    errors::ErrorDetails note;
                    note.err = errors::ErrorDetails::Error::tab_converted_to_spaces;
                    note.type = errors::ErrorDetails::Type::note;
                    note.code_page = code_page;
                    note.token = diagnostics->token;
                    note.print_source_line = false;
                    err = mapAllocatorError(diagnostics->diagnostics->append(note));
                    if (err != AllocatorError::Ok) return err;
                    seen_tab = true;
                }
                const size_t cols = columnsUntilTabStop(column, 8);
                num_pending_spaces = static_cast<uint8_t>(cols - 1);
                index += codepoint.byte_len;
                ParsedCodepoint parsed;
                parsed.codepoint = ' ';
                out = parsed;
                return AllocatorError::Ok;
            }
            default: {
                index += codepoint.byte_len;
                ParsedCodepoint parsed;
                parsed.codepoint = c;
                out = parsed;
                return AllocatorError::Ok;
            }
            }
            break;
        case State::quote:
            switch (c) {
            case '"': {
                index += codepoint.byte_len;
                ParsedCodepoint parsed;
                parsed.codepoint = '"';
                out = parsed;
                return AllocatorError::Ok;
            }
            default:
                assert(false);
                break;
            }
            break;
        case State::newline:
            if (c == '\r' || c == ' ' || c == '\t' || c == '\n' || c == 0x0b || c == 0x0c || c == 0xa0) {
                // consume
            } else {
                backtrack = true;
                pending_codepoint = '\n';
                ParsedCodepoint parsed;
                parsed.codepoint = ' ';
                out = parsed;
                return AllocatorError::Ok;
            }
            break;
        case State::escaped:
            if (c == '\r') {
                state = State::escaped_cr;
            } else if (c == '\n') {
                state = State::escaped_newlines;
            } else if (c >= '0' && c <= '7') {
                std::optional<uint8_t> digit = utils::charToDigit(static_cast<char>(c), 8);
                assert(digit.has_value());
                string_escape_n = *digit;
                string_escape_i = 1;
                state = State::escaped_octal;
            } else if (c == 'x' || c == 'X') {
                string_escape_n = 0;
                string_escape_i = 0;
                state = State::escaped_hex;
            } else {
                switch (c) {
                case 'a':
                case 'A': {
                    index += codepoint.byte_len;
                    ParsedCodepoint parsed;
                    parsed.codepoint = '\x08';
                    out = parsed;
                    return AllocatorError::Ok;
                }
                case 'n': {
                    index += codepoint.byte_len;
                    ParsedCodepoint parsed;
                    parsed.codepoint = '\n';
                    out = parsed;
                    return AllocatorError::Ok;
                }
                case 'r': {
                    index += codepoint.byte_len;
                    ParsedCodepoint parsed;
                    parsed.codepoint = '\r';
                    out = parsed;
                    return AllocatorError::Ok;
                }
                case 't':
                case 'T': {
                    index += codepoint.byte_len;
                    ParsedCodepoint parsed;
                    parsed.codepoint = '\t';
                    out = parsed;
                    return AllocatorError::Ok;
                }
                case '\\': {
                    index += codepoint.byte_len;
                    ParsedCodepoint parsed;
                    parsed.codepoint = '\\';
                    out = parsed;
                    return AllocatorError::Ok;
                }
                case '"': {
                    backtrack = true;
                    break;
                }
                default:
                    if (declared_string_type == StringType::wide) {
                        if (c == '\t') {
                            if (diagnostics != std::nullopt && !seen_tab) {
                                errors::ErrorDetails warning;
                                warning.err = errors::ErrorDetails::Error::tab_converted_to_spaces;
                                warning.type = errors::ErrorDetails::Type::warning;
                                warning.code_page = code_page;
                                warning.token = diagnostics->token;
                                AllocatorError err = mapAllocatorError(diagnostics->diagnostics->append(warning));
                                if (err != AllocatorError::Ok) return err;

                                errors::ErrorDetails note;
                                note.err = errors::ErrorDetails::Error::tab_converted_to_spaces;
                                note.type = errors::ErrorDetails::Type::note;
                                note.code_page = code_page;
                                note.token = diagnostics->token;
                                note.print_source_line = false;
                                err = mapAllocatorError(diagnostics->diagnostics->append(note));
                                if (err != AllocatorError::Ok) return err;
                                seen_tab = true;
                            }
                            const size_t cols = columnsUntilTabStop(column, 8);
                            if (cols > 1) {
                                num_pending_spaces = static_cast<uint8_t>(cols - 2);
                                index += codepoint.byte_len;
                                ParsedCodepoint parsed;
                                parsed.codepoint = ' ';
                                out = parsed;
                                return AllocatorError::Ok;
                            }
                        }
                        if (c >= 0x10000 && c != code_pages::Codepoint::invalid) {
                            index += codepoint.byte_len;
                            ParsedCodepoint parsed;
                            parsed.codepoint = c;
                            parsed.escaped_surrogate_pair = true;
                            out = parsed;
                            return AllocatorError::Ok;
                        }
                    } else {
                        backtrack = true;
                        ParsedCodepoint parsed;
                        parsed.codepoint = '\\';
                        out = parsed;
                        return AllocatorError::Ok;
                    }
                    break;
                }
                state = State::normal;
            }
            break;
        case State::escaped_cr:
            if (c == '\r') {
                // consume
            } else if (c == '\n') {
                state = State::escaped_newlines;
            } else {
                backtrack = true;
                ParsedCodepoint parsed;
                parsed.codepoint = '\\';
                out = parsed;
                return AllocatorError::Ok;
            }
            break;
        case State::escaped_newlines:
            if (c == '\r' || c == '\n' || c == '\t' || c == ' ' || c == 0x0b || c == 0x0c || c == 0xa0) {
                // consume
            } else {
                backtrack = true;
                state = State::normal;
            }
            break;
        case State::escaped_octal:
            if (c >= '0' && c <= '7') {
                string_escape_n = static_cast<uint16_t>(string_escape_n * 8);
                std::optional<uint8_t> digit = utils::charToDigit(static_cast<char>(c), 8);
                assert(digit.has_value());
                string_escape_n = static_cast<uint16_t>(string_escape_n + *digit);
                string_escape_i += 1;
                if (string_escape_i == max_octal_escape_digits) {
                    index += codepoint.byte_len;
                    ParsedCodepoint parsed;
                    parsed.codepoint = string_escape_n;
                    parsed.from_escaped_integer = true;
                    out = parsed;
                    return AllocatorError::Ok;
                }
            } else {
                backtrack = true;
                ParsedCodepoint parsed;
                parsed.codepoint = string_escape_n;
                parsed.from_escaped_integer = true;
                out = parsed;
                return AllocatorError::Ok;
            }
            break;
        case State::escaped_hex:
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
                string_escape_n = static_cast<uint16_t>(string_escape_n * 16);
                std::optional<uint8_t> digit = utils::charToDigit(static_cast<char>(c), 16);
                assert(digit.has_value());
                string_escape_n = static_cast<uint16_t>(string_escape_n + *digit);
                string_escape_i += 1;
                if (string_escape_i == max_hex_escape_digits) {
                    index += codepoint.byte_len;
                    ParsedCodepoint parsed;
                    parsed.codepoint = string_escape_n;
                    parsed.from_escaped_integer = true;
                    out = parsed;
                    return AllocatorError::Ok;
                }
            } else {
                backtrack = true;
                ParsedCodepoint parsed;
                parsed.codepoint = string_escape_n;
                parsed.from_escaped_integer = true;
                out = parsed;
                return AllocatorError::Ok;
            }
            break;
        }

        if (!backtrack) index += codepoint.byte_len;
    }

    switch (state) {
    case State::normal:
    case State::escaped_newlines:
        break;
    case State::newline: {
        pending_codepoint = '\n';
        ParsedCodepoint parsed;
        parsed.codepoint = ' ';
        out = parsed;
        return AllocatorError::Ok;
    }
    case State::escaped:
    case State::escaped_cr: {
        ParsedCodepoint parsed;
        parsed.codepoint = '\\';
        out = parsed;
        return AllocatorError::Ok;
    }
    case State::escaped_octal:
    case State::escaped_hex: {
        ParsedCodepoint parsed;
        parsed.codepoint = string_escape_n;
        parsed.from_escaped_integer = true;
        out = parsed;
        return AllocatorError::Ok;
    }
    case State::quote:
        assert(false);
        break;
    }

    return AllocatorError::Ok;
}

template <StringType literal_type>
AllocatorError parseQuotedString(
    SourceBytes bytes, StringParseOptions options,
    typename QuotedStringResult<literal_type>::type &out) {
    using T = std::conditional_t<literal_type == StringType::ascii, uint8_t, uint16_t>;
    assert(bytes.slice.size() >= 2);

    out.clear();
    out.reserve(bytes.slice.size());

    IterativeStringParser iterative_parser = IterativeStringParser::init(bytes, options);

    while (true) {
        std::optional<IterativeStringParser::ParsedCodepoint> parsed_opt;
        AllocatorError err = iterative_parser.next(parsed_opt);
        if (err != AllocatorError::Ok) return err;
        if (!parsed_opt.has_value()) break;
        const IterativeStringParser::ParsedCodepoint parsed = *parsed_opt;
        const uint32_t c = parsed.codepoint;
        if constexpr (literal_type == StringType::ascii) {
            switch (options.output_code_page) {
            case code_pages::SupportedCodePage::windows1252: {
                if (parsed.from_escaped_integer) {
                    out.push_back(static_cast<char>(static_cast<uint8_t>(c)));
                } else {
                    std::optional<uint8_t> best_fit = windows1252::bestFitFromCodepoint(c);
                    if (best_fit.has_value()) {
                        out.push_back(static_cast<char>(*best_fit));
                    } else if (c < 0x10000 || c == code_pages::Codepoint::invalid) {
                        out.push_back('?');
                    } else {
                        out.push_back('?');
                        out.push_back('?');
                    }
                }
                break;
            }
            case code_pages::SupportedCodePage::utf8: {
                uint32_t codepoint_to_encode = c;
                if (parsed.from_escaped_integer) {
                    codepoint_to_encode = static_cast<uint8_t>(c);
                }
                const bool escaped_integer_outside_ascii_range =
                    parsed.from_escaped_integer && codepoint_to_encode > 0x7F;
                if (escaped_integer_outside_ascii_range || c == code_pages::Codepoint::invalid) {
                    codepoint_to_encode = 0xFFFD;
                }
                uint8_t utf8_buf[4] = {};
                std::optional<uint8_t> utf8_len = utils::utf8Encode(codepoint_to_encode, utf8_buf);
                assert(utf8_len.has_value());
                out.append(reinterpret_cast<const char *>(utf8_buf), *utf8_len);
                break;
            }
            }
        } else {
            assert(iterative_parser.declared_string_type == StringType::wide);
            if (parsed.from_escaped_integer) {
                appendLittleU16(out, static_cast<uint16_t>(c));
            } else if (c == code_pages::Codepoint::invalid) {
                appendLittleU16(out, 0xFFFD);
            } else if (c < 0x10000) {
                appendLittleU16(out, static_cast<uint16_t>(c));
            } else {
                if (!parsed.escaped_surrogate_pair) {
                    const uint16_t high = static_cast<uint16_t>((c - 0x10000) >> 10) + 0xD800;
                    appendLittleU16(out, high);
                }
                const uint16_t low = static_cast<uint16_t>(c & 0x3FF) + 0xDC00;
                appendLittleU16(out, low);
            }
        }
    }

    return AllocatorError::Ok;
}

template AllocatorError parseQuotedString<StringType::ascii>(
    SourceBytes bytes, StringParseOptions options, std::string &out);
template AllocatorError parseQuotedString<StringType::wide>(
    SourceBytes bytes, StringParseOptions options, std::u16string &out);

AllocatorError parseQuotedAsciiString(SourceBytes bytes, StringParseOptions options, std::string &out) {
    assert(bytes.slice.size() >= 2);
    return parseQuotedString<StringType::ascii>(bytes, options, out);
}

AllocatorError parseQuotedWideString(SourceBytes bytes, StringParseOptions options, std::u16string &out) {
    assert(bytes.slice.size() >= 3);
    return parseQuotedString<StringType::wide>(bytes, options, out);
}

AllocatorError parseQuotedStringAsWideString(
    SourceBytes bytes, StringParseOptions options, std::u16string &out) {
    assert(bytes.slice.size() >= 2);

    if (bytes.slice[0] == 'l' || bytes.slice[0] == 'L') {
        return parseQuotedWideString(bytes, options, out);
    }

    out.clear();
    out.reserve(bytes.slice.size());

    IterativeStringParser iterative_parser = IterativeStringParser::init(bytes, options);

    while (true) {
        std::optional<IterativeStringParser::ParsedCodepoint> parsed_opt;
        AllocatorError err = iterative_parser.next(parsed_opt);
        if (err != AllocatorError::Ok) return err;
        if (!parsed_opt.has_value()) break;
        const IterativeStringParser::ParsedCodepoint parsed = *parsed_opt;
        const uint32_t c = parsed.codepoint;
        if (parsed.from_escaped_integer) {
            assert(c != code_pages::Codepoint::invalid);
            const uint8_t byte_to_interpret = static_cast<uint8_t>(c);
            uint16_t code_unit_to_encode = 0;
            switch (options.output_code_page) {
            case code_pages::SupportedCodePage::windows1252:
                code_unit_to_encode = windows1252::toCodepoint(byte_to_interpret);
                break;
            case code_pages::SupportedCodePage::utf8:
                code_unit_to_encode = (byte_to_interpret > 0x7F) ? 0xFFFD : byte_to_interpret;
                break;
            }
            appendLittleU16(out, code_unit_to_encode);
        } else if (c == code_pages::Codepoint::invalid) {
            appendLittleU16(out, 0xFFFD);
        } else if (c < 0x10000) {
            appendLittleU16(out, static_cast<uint16_t>(c));
        } else {
            if (!parsed.escaped_surrogate_pair) {
                const uint16_t high = static_cast<uint16_t>((c - 0x10000) >> 10) + 0xD800;
                appendLittleU16(out, high);
            }
            const uint16_t low = static_cast<uint16_t>(c & 0x3FF) + 0xDC00;
            appendLittleU16(out, low);
        }
    }

    return AllocatorError::Ok;
}

size_t columnsUntilTabStop(size_t column, size_t tab_columns) {
    return tab_columns - (column % tab_columns);
}

size_t columnWidth(size_t cur_column, uint8_t c, size_t tab_columns) {
    switch (c) {
    case '\t': return columnsUntilTabStop(cur_column, tab_columns);
    default: return 1;
    }
}

uint16_t Number::asWord() const {
    return static_cast<uint16_t>(value);
}

Number Number::evaluateOperator(Number lhs, uint8_t operator_char, Number rhs) {
    uint32_t result = 0;
    switch (operator_char) {
    case '-': result = lhs.value - rhs.value; break;
    case '+': result = lhs.value + rhs.value; break;
    case '|': result = lhs.value | rhs.value; break;
    case '&': result = lhs.value & rhs.value; break;
    default:
        assert(false);
        break;
    }
    Number out;
    out.value = result;
    out.is_long = lhs.is_long || rhs.is_long;
    return out;
}

Number parseNumberLiteral(SourceBytes bytes) {
    assert(bytes.slice.size() > 0);
    Number result;
    result.value = 0;
    result.is_long = false;
    uint8_t radix = 10;
    std::string_view buf = bytes.slice;

    enum class Prefix { none, minus, complement };
    Prefix prefix = Prefix::none;
    switch (buf[0]) {
    case '-':
        prefix = Prefix::minus;
        buf = buf.substr(1);
        break;
    case '~':
        prefix = Prefix::complement;
        buf = buf.substr(1);
        break;
    default:
        break;
    }

    if (buf.size() > 2 && buf[0] == '0') {
        switch (buf[1]) {
        case 'o':
            radix = 8;
            buf = buf.substr(2);
            break;
        case 'x':
        case 'X':
            radix = 16;
            buf = buf.substr(2);
            break;
        default:
            break;
        }
    }

    size_t i = 0;
    while (true) {
        std::optional<code_pages::Codepoint> codepoint_opt =
            code_pages::codepointAt(bytes.code_page, i, buf);
        if (!codepoint_opt.has_value()) break;
        const code_pages::Codepoint codepoint = *codepoint_opt;
        const uint32_t c = codepoint.value;
        if (c == 'L' || c == 'l') {
            result.is_long = true;
            break;
        }
        bool stop = false;
        uint8_t digit = 0;
        if (c <= 0x7F) {
            std::optional<uint8_t> maybe_digit =
                utils::charToDigit(static_cast<char>(c), radix);
            if (!maybe_digit.has_value()) {
                stop = true;
            } else {
                digit = *maybe_digit;
            }
        } else {
            stop = true;
        }
        if (stop) break;

        if (result.value != 0) {
            result.value = result.value * radix;
        }
        result.value = result.value + digit;

        i += codepoint.byte_len;
    }

    switch (prefix) {
    case Prefix::none:
        break;
    case Prefix::minus:
        result.value = 0u - result.value;
        break;
    case Prefix::complement:
        result.value = ~result.value;
        break;
    }

    return result;
}

} // namespace literals
} // namespace rc
