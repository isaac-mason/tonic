#include "test.h"

#include <cstddef>

#include "rc/ast.h"

using rc::ast::CodePageLookup;
using rc::code_pages::SupportedCodePage;

TEST("CodePageLookup") {
    CodePageLookup lookup = CodePageLookup::init(SupportedCodePage::windows1252);

    EXPECT_EQ(rc::ast::AllocatorError::Ok, lookup.setForLineNum(5, SupportedCodePage::utf8));
    EXPECT_EQ(SupportedCodePage::windows1252, lookup.getForLineNum(1));
    EXPECT_EQ(SupportedCodePage::windows1252, lookup.getForLineNum(2));
    EXPECT_EQ(SupportedCodePage::windows1252, lookup.getForLineNum(3));
    EXPECT_EQ(SupportedCodePage::windows1252, lookup.getForLineNum(4));
    EXPECT_EQ(SupportedCodePage::utf8, lookup.getForLineNum(5));
    EXPECT_EQ(static_cast<size_t>(5), lookup.lookup.size());

    EXPECT_EQ(rc::ast::AllocatorError::Ok, lookup.setForLineNum(7, SupportedCodePage::windows1252));
    EXPECT_EQ(SupportedCodePage::windows1252, lookup.getForLineNum(1));
    EXPECT_EQ(SupportedCodePage::windows1252, lookup.getForLineNum(2));
    EXPECT_EQ(SupportedCodePage::windows1252, lookup.getForLineNum(3));
    EXPECT_EQ(SupportedCodePage::windows1252, lookup.getForLineNum(4));
    EXPECT_EQ(SupportedCodePage::utf8, lookup.getForLineNum(5));
    EXPECT_EQ(SupportedCodePage::utf8, lookup.getForLineNum(6));
    EXPECT_EQ(SupportedCodePage::windows1252, lookup.getForLineNum(7));
    EXPECT_EQ(static_cast<size_t>(7), lookup.lookup.size());

    lookup.deinit();
}
