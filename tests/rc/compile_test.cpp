#include "test.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <random>

#include "rc/ast.h"
#include "rc/code_pages.h"
#include "rc/compile.h"
#include "rc/lex.h"

using rc::ast::CodePageLookup;
using rc::ast::Node;
using rc::code_pages::SupportedCodePage;
using rc::compile::StringTable;
using rc::lex::Token;

namespace {

// Reproduces the StringTable test's makeDummyToken helper.
Token makeDummyToken(size_t id) {
    Token token;
    token.id = Token::Id::invalid;
    token.start = id;
    token.end = id;
    token.line_number = id;
    return token;
}

} // namespace

TEST("StringTable") {
    StringTable string_table;
    CodePageLookup code_page_lookup = CodePageLookup::init(SupportedCodePage::windows1252);

    Node::StringTable dummy_node;
    dummy_node.type = makeDummyToken(0);
    dummy_node.begin_token = makeDummyToken(0);
    dummy_node.end_token = makeDummyToken(0);

    std::array<uint16_t, 100> ids{};
    for (uint16_t i = 0; i < ids.size(); i++) {
        ids[i] = i;
    }
    std::mt19937 rng(0);
    std::shuffle(ids.begin(), ids.end(), rng);

    for (uint16_t id : ids) {
        StringTable::SetError err = string_table.set(id, makeDummyToken(id),
            &dummy_node.base, "", &code_page_lookup, 0, 0);
        EXPECT_EQ(StringTable::SetError::Ok, err);
    }

    for (uint16_t id = 0; id < 100; id++) {
        Token dummy = makeDummyToken(id);
        StringTable::SetError err = string_table.set(id, dummy, &dummy_node.base,
            "", &code_page_lookup, 0, 0);
        EXPECT_EQ(StringTable::SetError::StringAlreadyDefined, err);
        std::optional<Token> got = string_table.get(id);
        EXPECT_EQ(true, got.has_value());
        if (got.has_value()) {
            EXPECT_EQ(dummy.id, got->id);
            EXPECT_EQ(dummy.start, got->start);
            EXPECT_EQ(dummy.end, got->end);
            EXPECT_EQ(dummy.line_number, got->line_number);
        }
    }

    EXPECT_EQ(false, string_table.get(100).has_value());

    string_table.deinit();
    code_page_lookup.deinit();
}
