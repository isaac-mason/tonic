#include "test.h"

#include "rc/code_pages.h"
#include "rc/disjoint_code_page.h"

using rc::code_pages::SupportedCodePage;
using rc::disjoint_code_page::hasDisjointCodePage;

TEST("hasDisjointCodePage") {
    EXPECT_EQ(true, hasDisjointCodePage("#pragma code_page(65001)\n", nullptr,
                                        SupportedCodePage::windows1252));
    EXPECT_EQ(true, hasDisjointCodePage("\xA0\n#pragma code_page(65001)\n", nullptr,
                                        SupportedCodePage::windows1252));
    EXPECT_EQ(true, hasDisjointCodePage("\xC2\xA0\n#pragma code_page(1252)\n", nullptr,
                                        SupportedCodePage::utf8));
    EXPECT_EQ(true, hasDisjointCodePage("#pragma foo\n#pragma code_page(65001)\n", nullptr,
                                        SupportedCodePage::windows1252));
    EXPECT_EQ(true, hasDisjointCodePage("#pragma code_page(1234567)\n#pragma code_page(65001)\n",
                                        nullptr, SupportedCodePage::windows1252));

    EXPECT_EQ(false, hasDisjointCodePage("#if 1\n#endif\n#pragma code_page(65001)", nullptr,
                                         SupportedCodePage::windows1252));
    EXPECT_EQ(false, hasDisjointCodePage("// comment\n#pragma code_page(65001)", nullptr,
                                         SupportedCodePage::windows1252));
    EXPECT_EQ(false, hasDisjointCodePage("/* comment */\n#pragma code_page(65001)", nullptr,
                                         SupportedCodePage::windows1252));
}

TEST("multiline comment edge case") {
    // Zig returns error.SkipZigTest before asserting.
}
