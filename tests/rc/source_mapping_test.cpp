#include "test.h"

#include <cstddef>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

#include "rc/source_mapping.h"

using rc::source_mapping::CollapseError;
using rc::source_mapping::ParseAndRemoveLineCommandsError;
using rc::source_mapping::ParseAndRemoveLineCommandsOptions;
using rc::source_mapping::ParseFilenameError;
using rc::source_mapping::ParseLineCommandsResult;
using rc::source_mapping::PutError;
using rc::source_mapping::SetError;
using rc::source_mapping::SourceMappings;
using rc::source_mapping::parseAndRemoveLineCommands;
using rc::source_mapping::parseAndRemoveLineCommandsAlloc;
using rc::source_mapping::parseFilename;

namespace {

struct ExpectedSourceSpan {
    size_t start_line;
    size_t end_line;
    std::string_view filename;
};

void testParseFilename(std::string_view expected, std::string_view input) {
    std::string parsed;
    ParseFilenameError err = parseFilename(input, parsed);
    EXPECT_EQ(ParseFilenameError::Ok, err);
    if (err == ParseFilenameError::Ok) EXPECT_EQ(expected, std::string_view(parsed));
}

void expectEqualMappings(
    std::initializer_list<ExpectedSourceSpan> expected_spans, const SourceMappings &mappings) {
    EXPECT_EQ(expected_spans.size(), mappings.end_line);
    size_t i = 0;
    for (const ExpectedSourceSpan &expected_span : expected_spans) {
        size_t line_num = i + 1;
        std::optional<SourceMappings::CorrespondingSpan> span_opt =
            mappings.getCorrespondingSpan(line_num);
        EXPECT_EQ(true, span_opt.has_value());
        if (!span_opt.has_value()) {
            i += 1;
            continue;
        }
        SourceMappings::CorrespondingSpan span = *span_opt;
        std::string_view filename = mappings.files.get(span.filename_offset);
        EXPECT_EQ(expected_span.start_line, span.start_line);
        EXPECT_EQ(expected_span.end_line, span.end_line);
        EXPECT_EQ(expected_span.filename, filename);
        i += 1;
    }
}

void testParseAndRemoveLineCommands(
    std::string_view expected, std::initializer_list<ExpectedSourceSpan> expected_spans,
    std::string_view source, ParseAndRemoveLineCommandsOptions options) {
    ParseLineCommandsResult results;
    ParseAndRemoveLineCommandsError err = parseAndRemoveLineCommandsAlloc(source, options, results);
    EXPECT_EQ(ParseAndRemoveLineCommandsError::Ok, err);
    if (err != ParseAndRemoveLineCommandsError::Ok) return;

    EXPECT_EQ(expected, std::string_view(results.result));

    expectEqualMappings(expected_spans, results.mappings);
    results.mappings.deinit();
}

ParseAndRemoveLineCommandsOptions initialFilename(std::string_view name) {
    ParseAndRemoveLineCommandsOptions options;
    options.initial_filename = name;
    return options;
}

} // namespace

TEST("parseFilename") {
    testParseFilename("'\"?\\\t\n\r\x11", "\\'\\\"\\?\\\\\\t\\n\\r\\x11");
    testParseFilename("\xABz\x53", "\\xABz\\123");
    testParseFilename("\xAB" "CDEF", "\\xABCDEF");
    testParseFilename("⚡⚡", "\\u26A1\\U000026A1");
    std::string parsed;
    EXPECT_EQ(ParseFilenameError::InvalidString, parseFilename("\"", parsed));
    EXPECT_EQ(ParseFilenameError::InvalidString, parseFilename("\\", parsed));
    EXPECT_EQ(ParseFilenameError::InvalidString, parseFilename("\\u", parsed));
    EXPECT_EQ(ParseFilenameError::InvalidString, parseFilename("\\U", parsed));
    EXPECT_EQ(ParseFilenameError::InvalidString, parseFilename("\\x", parsed));
    EXPECT_EQ(ParseFilenameError::InvalidString, parseFilename("\\xZZ", parsed));
    EXPECT_EQ(ParseFilenameError::InvalidString, parseFilename("\\777", parsed));
}

TEST("SourceMappings collapse") {
    SourceMappings mappings;
    uint32_t filename_offset = 0;
    EXPECT_EQ(PutError::Ok, mappings.files.put("test.rc", filename_offset));

    EXPECT_EQ(SetError::Ok, mappings.set(1, 1, filename_offset));
    EXPECT_EQ(SetError::Ok, mappings.set(5, 5, filename_offset));

    EXPECT_EQ(CollapseError::Ok, mappings.collapse(2, 2));

    EXPECT_EQ(static_cast<size_t>(3), mappings.end_line);
    std::optional<SourceMappings::CorrespondingSpan> span_1 = mappings.getCorrespondingSpan(1);
    EXPECT_EQ(true, span_1.has_value());
    if (span_1.has_value()) {
        EXPECT_EQ(static_cast<size_t>(1), span_1->start_line);
        EXPECT_EQ(static_cast<size_t>(1), span_1->end_line);
    }
    std::optional<SourceMappings::CorrespondingSpan> span_2 = mappings.getCorrespondingSpan(2);
    EXPECT_EQ(true, span_2.has_value());
    if (span_2.has_value()) {
        EXPECT_EQ(static_cast<size_t>(2), span_2->start_line);
        EXPECT_EQ(static_cast<size_t>(4), span_2->end_line);
    }
    std::optional<SourceMappings::CorrespondingSpan> span_3 = mappings.getCorrespondingSpan(3);
    EXPECT_EQ(true, span_3.has_value());
    if (span_3.has_value()) {
        EXPECT_EQ(static_cast<size_t>(5), span_3->start_line);
        EXPECT_EQ(static_cast<size_t>(5), span_3->end_line);
    }
    mappings.deinit();
}

TEST("basic") {
    testParseAndRemoveLineCommands("", {
        {1, 1, "blah.rc"},
    }, "#line 1 \"blah.rc\"", ParseAndRemoveLineCommandsOptions{});
}

TEST("only removes line commands") {
    testParseAndRemoveLineCommands(
        "#pragma code_page(65001)", {
            {1, 1, "blah.rc"},
        },
        "#line 1 \"blah.rc\"\n#pragma code_page(65001)",
        ParseAndRemoveLineCommandsOptions{});
}

TEST("whitespace and line endings") {
    testParseAndRemoveLineCommands("", {
        {1, 1, "blah.rc"},
    }, "#line  \t 1 \t \"blah.rc\"\r\n", ParseAndRemoveLineCommandsOptions{});
}

TEST("example") {
    testParseAndRemoveLineCommands(
        "\nincluded RCDATA {\"hello\"}", {
            {1, 1, "./included.rc"},
            {2, 2, "./included.rc"},
        },
        "#line 1 \"rcdata.rc\"\n"
        "#line 1 \"<built-in>\"\n"
        "#line 1 \"<built-in>\"\n"
        "#line 355 \"<built-in>\"\n"
        "#line 1 \"<command line>\"\n"
        "#line 1 \"<built-in>\"\n"
        "#line 1 \"rcdata.rc\"\n"
        "#line 1 \"./header.h\"\n"
        "\n"
        "\n"
        "2 RCDATA {\"blah\"}\n"
        "\n"
        "\n"
        "#line 1 \"./included.rc\"\n"
        "\n"
        "included RCDATA {\"hello\"}\n"
        "#line 7 \"./header.h\"\n"
        "#line 1 \"rcdata.rc\"",
        ParseAndRemoveLineCommandsOptions{});
}

TEST("CRLF and other line endings") {
    testParseAndRemoveLineCommands(
        "hello\r\n#pragma code_page(65001)\r\nworld", {
            {1, 1, "crlf.rc"},
            {2, 2, "crlf.rc"},
            {3, 3, "crlf.rc"},
        },
        "#line 1 \"crlf.rc\"\r\n#line 1 \"<built-in>\"\r#line 1 \"crlf.rc\"\n\rhello\r\n#pragma code_page(65001)\r\nworld\r\n",
        ParseAndRemoveLineCommandsOptions{});
}

TEST("no line commands") {
    testParseAndRemoveLineCommands(
        "1 RCDATA {\"blah\"}\n2 RCDATA {\"blah\"}", {
            {1, 1, "blah.rc"},
            {2, 2, "blah.rc"},
        },
        "1 RCDATA {\"blah\"}\n2 RCDATA {\"blah\"}",
        initialFilename("blah.rc"));
}

TEST("in place") {
    std::string mut_source = "#line 1 \"blah.rc\"";
    ParseLineCommandsResult result;
    ParseAndRemoveLineCommandsError err = parseAndRemoveLineCommands(
        mut_source, reinterpret_cast<uint8_t *>(mut_source.data()), mut_source.size(),
        ParseAndRemoveLineCommandsOptions{}, result);
    EXPECT_EQ(ParseAndRemoveLineCommandsError::Ok, err);
    if (err == ParseAndRemoveLineCommandsError::Ok) {
        EXPECT_EQ(std::string_view(""), std::string_view(result.result));
        result.mappings.deinit();
    }
}

TEST("line command within a multiline comment") {
    testParseAndRemoveLineCommands(
        "/*\n#line 1 \"irrelevant.rc\"\n\n\n*/", {
            {1, 1, "blah.rc"},
            {2, 2, "blah.rc"},
            {3, 3, "blah.rc"},
            {4, 4, "blah.rc"},
            {5, 5, "blah.rc"},
        },
        "/*\n#line 1 \"irrelevant.rc\"\n\n\n*/",
        initialFilename("blah.rc"));

    // * but without / directly after
    testParseAndRemoveLineCommands(
        "/** /\n#line 1 \"irrelevant.rc\"\n*/", {
            {1, 1, "blah.rc"},
            {2, 2, "blah.rc"},
            {3, 3, "blah.rc"},
        },
        "/** /\n#line 1 \"irrelevant.rc\"\n*/",
        initialFilename("blah.rc"));

    // /** and **/
    testParseAndRemoveLineCommands(
        "/**\n#line 1 \"irrelevant.rc\"\n**/\nfoo", {
            {1, 1, "blah.rc"},
            {2, 2, "blah.rc"},
            {3, 3, "blah.rc"},
            {20, 20, "blah.rc"},
        },
        "/**\n#line 1 \"irrelevant.rc\"\n**/\n#line 20 \"blah.rc\"\nfoo",
        initialFilename("blah.rc"));
}

TEST("whitespace preservation") {
    testParseAndRemoveLineCommands(
        "  /\n/", {
            {1, 1, "blah.rc"},
            {2, 2, "blah.rc"},
        },
        "  /\n/",
        initialFilename("blah.rc"));
}

TEST("preprocessor line with a multiline comment after") {
    testParseAndRemoveLineCommands(
        "#pragma test /*\n\n*/", {
            {1, 1, "blah.rc"},
            {2, 2, "blah.rc"},
            {3, 3, "blah.rc"},
        },
        "#pragma test /*\n\n*/",
        initialFilename("blah.rc"));
}

TEST("comment after line command") {
    std::string mut_source = "#line 1 \"blah.rc\" /*";
    ParseLineCommandsResult result;
    EXPECT_EQ(ParseAndRemoveLineCommandsError::InvalidLineCommand,
        parseAndRemoveLineCommands(
            mut_source, reinterpret_cast<uint8_t *>(mut_source.data()), mut_source.size(),
            ParseAndRemoveLineCommandsOptions{}, result));
}

TEST("line command with 0 as line number") {
    std::string mut_source = "#line 0 \"blah.rc\"";
    ParseLineCommandsResult result;
    EXPECT_EQ(ParseAndRemoveLineCommandsError::InvalidLineCommand,
        parseAndRemoveLineCommands(
            mut_source, reinterpret_cast<uint8_t *>(mut_source.data()), mut_source.size(),
            ParseAndRemoveLineCommandsOptions{}, result));
}

TEST("line number limits") {
    // TODO: Avoid usize for line numbers
    if (sizeof(size_t) != 8) return;

    // greater than i64 max
    testParseAndRemoveLineCommands(
        "", {
            {11111111111111111111ULL, 11111111111111111111ULL, "blah.rc"},
        },
        "#line 11111111111111111111 \"blah.rc\"",
        initialFilename("blah.rc"));

    // equal to u64 max, overflows on line number increment
    {
        std::string mut_source = "#line 18446744073709551615 \"blah.rc\"";
        ParseLineCommandsResult result;
        EXPECT_EQ(ParseAndRemoveLineCommandsError::LineNumberOverflow,
            parseAndRemoveLineCommands(
                mut_source, reinterpret_cast<uint8_t *>(mut_source.data()), mut_source.size(),
                ParseAndRemoveLineCommandsOptions{}, result));
    }

    // greater than u64 max
    {
        std::string mut_source = "#line 18446744073709551616 \"blah.rc\"";
        ParseLineCommandsResult result;
        EXPECT_EQ(ParseAndRemoveLineCommandsError::InvalidLineCommand,
            parseAndRemoveLineCommands(
                mut_source, reinterpret_cast<uint8_t *>(mut_source.data()), mut_source.size(),
                ParseAndRemoveLineCommandsOptions{}, result));
    }
}
