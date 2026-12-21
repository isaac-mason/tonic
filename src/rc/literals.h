#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "rc/code_pages.h"
#include "rc/errors.h"

namespace rc {
namespace literals {

enum class AllocatorError { Ok, OutOfMemory };

bool isValidNumberDataLiteral(std::string_view str);

struct SourceBytes {
    std::string_view slice;
    code_pages::SupportedCodePage code_page;
};

enum class StringType { ascii, wide };

struct StringParseOptions;

struct IterativeStringParser {
    struct ParsedCodepoint {
        uint32_t codepoint;
        bool from_escaped_integer = false;
        bool escaped_surrogate_pair = false;
    };

    std::string_view source;
    code_pages::SupportedCodePage code_page;
    StringType declared_string_type;
    std::optional<uint32_t> pending_codepoint = std::nullopt;
    uint8_t num_pending_spaces = 0;
    size_t index = 0;
    size_t column = 0;
    std::optional<errors::DiagnosticsContext> diagnostics = std::nullopt;
    bool seen_tab = false;

    static IterativeStringParser init(SourceBytes bytes, StringParseOptions options);
    AllocatorError next(std::optional<ParsedCodepoint> &out);
    AllocatorError nextUnchecked(std::optional<ParsedCodepoint> &out);
};

struct StringParseOptions {
    size_t start_column = 0;
    std::optional<errors::DiagnosticsContext> diagnostics = std::nullopt;
    code_pages::SupportedCodePage output_code_page;
};

template <StringType literal_type>
struct QuotedStringResult;
template <>
struct QuotedStringResult<StringType::ascii> {
    using type = std::string;
};
template <>
struct QuotedStringResult<StringType::wide> {
    using type = std::u16string;
};

template <StringType literal_type>
AllocatorError parseQuotedString(
    SourceBytes bytes, StringParseOptions options,
    typename QuotedStringResult<literal_type>::type &out);

AllocatorError parseQuotedAsciiString(
    SourceBytes bytes, StringParseOptions options, std::string &out);

AllocatorError parseQuotedWideString(
    SourceBytes bytes, StringParseOptions options, std::u16string &out);

AllocatorError parseQuotedStringAsWideString(
    SourceBytes bytes, StringParseOptions options, std::u16string &out);

size_t columnsUntilTabStop(size_t column, size_t tab_columns);
size_t columnWidth(size_t cur_column, uint8_t c, size_t tab_columns);

struct Number {
    uint32_t value;
    bool is_long = false;

    uint16_t asWord() const;
    static Number evaluateOperator(Number lhs, uint8_t operator_char, Number rhs);
};

Number parseNumberLiteral(SourceBytes bytes);

} // namespace literals
} // namespace rc
