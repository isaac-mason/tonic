#include "test.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "rc/comments.h"
#include "rc/source_mapping.h"

using rc::comments::RemoveCommentsError;
using rc::comments::removeComments;
using rc::comments::removeCommentsAlloc;
using rc::source_mapping::PutError;
using rc::source_mapping::SetError;
using rc::source_mapping::SourceMappings;

namespace {

void testRemoveComments(std::string_view expected, std::string_view source) {
    std::string result;
    RemoveCommentsError err = removeCommentsAlloc(source, nullptr, result);
    EXPECT_EQ(RemoveCommentsError::Ok, err);
    EXPECT_EQ(expected, std::string_view(result));
}

} // namespace

TEST("basic") {
    testRemoveComments("", "// comment");
    testRemoveComments("", "/* comment */");
}

TEST("mixed") {
    testRemoveComments("hello", "hello// comment");
    testRemoveComments("hello", "hel/* comment */lo");
}

TEST("within a string") {
    testRemoveComments("blah\"//som\\\"/*ething*/\"BLAH",
                       "blah\"//som\\\"/*ething*/\"BLAH");
}

TEST("line comments retain newlines") {
    testRemoveComments("\n\n", "// comment\n// comment\n// comment");
    testRemoveComments("\r\n", "//comment\r\n");
}

TEST("unfinished multiline comment") {
    testRemoveComments("unfinished\n", "unfinished/*\n");
}

TEST("crazy") {
    testRemoveComments("blah\"/*som*/\\\"\"BLAH",
                       "blah\"/*som*/\\\"\"/*ething*/BLAH");

    testRemoveComments("blah\"/*som*/\"BLAH RCDATA \"BEGIN END\n\n\nhello\n\"",
                       "blah\"/*som*/\"/*ething*/BLAH RCDATA \"BEGIN END\n// comment\n"
                       "//\"blah blah\" RCDATA {}\nhello\n\"");
}

TEST("multiline comment with newlines") {
    testRemoveComments("blahblah", "blah/*some\rthing*/blah");

    testRemoveComments("blah\nblah", "blah/*some\nthing*/blah");
    testRemoveComments("blah\r\nblah", "blah/*some\r\nthing*/blah");

    testRemoveComments("blah\n\n", "blah/*some\nthing*\n/bl*ah*/");
}

TEST("comments appended to a line") {
    testRemoveComments("blah \nblah", "blah // line comment\nblah");
    testRemoveComments("blah \r\nblah", "blah // line comment\r\nblah");
}

TEST("forward slash only") {
    testRemoveComments("  /\n/", "  /\n/");
}

TEST("remove comments with mappings") {
    std::string mut_source = "blah/*\rcommented line*\r/blah";
    SourceMappings mappings;
    uint32_t offset = 0;
    PutError put_err = mappings.files.put("test.rc", offset);
    EXPECT_EQ(PutError::Ok, put_err);
    EXPECT_EQ(SetError::Ok, mappings.set(1, 1, 0));
    EXPECT_EQ(SetError::Ok, mappings.set(2, 2, 0));
    EXPECT_EQ(SetError::Ok, mappings.set(3, 3, 0));

    std::string_view result;
    RemoveCommentsError err = removeComments(
        std::string_view(mut_source), reinterpret_cast<uint8_t *>(&mut_source[0]),
        mut_source.size(), &mappings, result);

    EXPECT_EQ(RemoveCommentsError::Ok, err);
    EXPECT_EQ(std::string_view("blahblah"), result);
    EXPECT_EQ(static_cast<size_t>(1), mappings.end_line);
    std::optional<SourceMappings::CorrespondingSpan> span = mappings.getCorrespondingSpan(1);
    EXPECT_EQ(true, span.has_value());
    if (span.has_value()) EXPECT_EQ(static_cast<size_t>(3), span->end_line);
    mappings.deinit();
}

TEST("in place") {
    std::string mut_source = "blah /* comment */ blah";
    std::string_view result;
    RemoveCommentsError err = removeComments(
        std::string_view(mut_source), reinterpret_cast<uint8_t *>(&mut_source[0]),
        mut_source.size(), nullptr, result);
    EXPECT_EQ(RemoveCommentsError::Ok, err);
    EXPECT_EQ(std::string_view("blah  blah"), result);
}
