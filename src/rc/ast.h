#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "rc/code_pages.h"
#include "rc/lex.h"
#include "rc/utils.h"

namespace rc {
namespace ast {

enum class AllocatorError { Ok, OutOfMemory };

struct Node;
struct Tree;

struct Node {
    enum class Id {
        root,
        resource_external,
        resource_raw_data,
        literal,
        binary_expression,
        grouped_expression,
        not_expression,
        accelerators,
        accelerator,
        dialog,
        control_statement,
        toolbar,
        menu,
        menu_item,
        menu_item_separator,
        menu_item_ex,
        popup,
        popup_ex,
        version_info,
        version_statement,
        block,
        block_value,
        block_value_value,
        string_table,
        string_table_string,
        language_statement,
        font_statement,
        simple_statement,
        invalid,
    };

    Id id;

    template <Id id_value>
    struct Type;

    template <Id id_value>
    typename Type<id_value>::type *cast();

    struct Root;
    struct ResourceExternal;
    struct ResourceRawData;
    struct Literal;
    struct BinaryExpression;
    struct GroupedExpression;
    struct NotExpression;
    struct Accelerators;
    struct Accelerator;
    struct Dialog;
    struct ControlStatement;
    struct Toolbar;
    struct Menu;
    struct MenuItem;
    struct MenuItemSeparator;
    struct MenuItemEx;
    struct Popup;
    struct PopupEx;
    struct VersionInfo;
    struct VersionStatement;
    struct Block;
    struct BlockValue;
    struct BlockValueValue;
    struct StringTable;
    struct StringTableString;
    struct LanguageStatement;
    struct FontStatement;
    struct SimpleStatement;
    struct Invalid;

    bool isNumberExpression() const;
    bool isStringLiteral() const;
    lex::Token getFirstToken() const;
    lex::Token getLastToken() const;
    utils::Writer::Error dump(const Tree *tree, utils::Writer *writer, size_t indent) const;
};

struct CodePageLookup {
    std::vector<code_pages::SupportedCodePage> lookup;
    code_pages::SupportedCodePage default_code_page;

    static CodePageLookup init(code_pages::SupportedCodePage default_code_page);
    void deinit();
    AllocatorError setForLineNum(size_t line_num, code_pages::SupportedCodePage code_page);
    AllocatorError setForToken(lex::Token token, code_pages::SupportedCodePage code_page);
    code_pages::SupportedCodePage getForLineNum(size_t line_num) const;
    code_pages::SupportedCodePage getForToken(lex::Token token) const;
};

struct Tree {
    Node *node;
    CodePageLookup input_code_pages;
    CodePageLookup output_code_pages;
    std::string_view source;

    void deinit();
    Node::Root *root();
    utils::Writer::Error dump(utils::Writer *writer) const;
};

struct Node::Root {
    Node base = Node{Node::Id::root};
    std::vector<Node *> body;
};

struct Node::ResourceExternal {
    Node base = Node{Node::Id::resource_external};
    lex::Token id;
    lex::Token type;
    std::vector<lex::Token> common_resource_attributes;
    Node *filename;
};

struct Node::ResourceRawData {
    Node base = Node{Node::Id::resource_raw_data};
    lex::Token id;
    lex::Token type;
    std::vector<lex::Token> common_resource_attributes;
    lex::Token begin_token;
    std::vector<Node *> raw_data;
    lex::Token end_token;
};

struct Node::Literal {
    Node base = Node{Node::Id::literal};
    lex::Token token;
};

struct Node::BinaryExpression {
    Node base = Node{Node::Id::binary_expression};
    lex::Token operator_token;
    Node *left;
    Node *right;
};

struct Node::GroupedExpression {
    Node base = Node{Node::Id::grouped_expression};
    lex::Token open_token;
    Node *expression;
    lex::Token close_token;
};

struct Node::NotExpression {
    Node base = Node{Node::Id::not_expression};
    lex::Token not_token;
    lex::Token number_token;
};

struct Node::Accelerators {
    Node base = Node{Node::Id::accelerators};
    lex::Token id;
    lex::Token type;
    std::vector<lex::Token> common_resource_attributes;
    std::vector<Node *> optional_statements;
    lex::Token begin_token;
    std::vector<Node *> accelerators;
    lex::Token end_token;
};

struct Node::Accelerator {
    Node base = Node{Node::Id::accelerator};
    Node *event;
    Node *idvalue;
    std::vector<lex::Token> type_and_options;
};

struct Node::Dialog {
    Node base = Node{Node::Id::dialog};
    lex::Token id;
    lex::Token type;
    std::vector<lex::Token> common_resource_attributes;
    Node *x;
    Node *y;
    Node *width;
    Node *height;
    Node *help_id = nullptr;
    std::vector<Node *> optional_statements;
    lex::Token begin_token;
    std::vector<Node *> controls;
    lex::Token end_token;
};

struct Node::ControlStatement {
    Node base = Node{Node::Id::control_statement};
    lex::Token type;
    std::optional<lex::Token> text = std::nullopt;
    Node *class_node = nullptr;
    Node *id;
    Node *x;
    Node *y;
    Node *width;
    Node *height;
    Node *style = nullptr;
    Node *exstyle = nullptr;
    Node *help_id = nullptr;
    std::optional<lex::Token> extra_data_begin = std::nullopt;
    std::vector<Node *> extra_data;
    std::optional<lex::Token> extra_data_end = std::nullopt;

    bool isUserDefined() const;
};

struct Node::Toolbar {
    Node base = Node{Node::Id::toolbar};
    lex::Token id;
    lex::Token type;
    std::vector<lex::Token> common_resource_attributes;
    Node *button_width;
    Node *button_height;
    lex::Token begin_token;
    std::vector<Node *> buttons;
    lex::Token end_token;
};

struct Node::Menu {
    Node base = Node{Node::Id::menu};
    lex::Token id;
    lex::Token type;
    std::vector<lex::Token> common_resource_attributes;
    std::vector<Node *> optional_statements;
    Node *help_id = nullptr;
    lex::Token begin_token;
    std::vector<Node *> items;
    lex::Token end_token;
};

struct Node::MenuItem {
    Node base = Node{Node::Id::menu_item};
    lex::Token menuitem;
    lex::Token text;
    Node *result;
    std::vector<lex::Token> option_list;
};

struct Node::MenuItemSeparator {
    Node base = Node{Node::Id::menu_item_separator};
    lex::Token menuitem;
    lex::Token separator;
};

struct Node::MenuItemEx {
    Node base = Node{Node::Id::menu_item_ex};
    lex::Token menuitem;
    lex::Token text;
    Node *id = nullptr;
    Node *type = nullptr;
    Node *state = nullptr;
};

struct Node::Popup {
    Node base = Node{Node::Id::popup};
    lex::Token popup;
    lex::Token text;
    std::vector<lex::Token> option_list;
    lex::Token begin_token;
    std::vector<Node *> items;
    lex::Token end_token;
};

struct Node::PopupEx {
    Node base = Node{Node::Id::popup_ex};
    lex::Token popup;
    lex::Token text;
    Node *id = nullptr;
    Node *type = nullptr;
    Node *state = nullptr;
    Node *help_id = nullptr;
    lex::Token begin_token;
    std::vector<Node *> items;
    lex::Token end_token;
};

struct Node::VersionInfo {
    Node base = Node{Node::Id::version_info};
    lex::Token id;
    lex::Token versioninfo;
    std::vector<lex::Token> common_resource_attributes;
    std::vector<Node *> fixed_info;
    lex::Token begin_token;
    std::vector<Node *> block_statements;
    lex::Token end_token;
};

struct Node::VersionStatement {
    Node base = Node{Node::Id::version_statement};
    lex::Token type;
    std::vector<Node *> parts;
};

struct Node::Block {
    Node base = Node{Node::Id::block};
    lex::Token identifier;
    lex::Token key;
    std::vector<Node *> values;
    lex::Token begin_token;
    std::vector<Node *> children;
    lex::Token end_token;
};

struct Node::BlockValue {
    Node base = Node{Node::Id::block_value};
    lex::Token identifier;
    lex::Token key;
    std::vector<Node *> values;
};

struct Node::BlockValueValue {
    Node base = Node{Node::Id::block_value_value};
    Node *expression;
    bool trailing_comma;
};

struct Node::StringTable {
    Node base = Node{Node::Id::string_table};
    lex::Token type;
    std::vector<lex::Token> common_resource_attributes;
    std::vector<Node *> optional_statements;
    lex::Token begin_token;
    std::vector<Node *> strings;
    lex::Token end_token;
};

struct Node::StringTableString {
    Node base = Node{Node::Id::string_table_string};
    Node *id;
    std::optional<lex::Token> maybe_comma = std::nullopt;
    lex::Token string;
};

struct Node::LanguageStatement {
    Node base = Node{Node::Id::language_statement};
    lex::Token language_token;
    Node *primary_language_id;
    Node *sublanguage_id;
};

struct Node::FontStatement {
    Node base = Node{Node::Id::font_statement};
    lex::Token identifier;
    Node *point_size;
    lex::Token typeface;
    Node *weight = nullptr;
    Node *italic = nullptr;
    Node *char_set = nullptr;
};

struct Node::SimpleStatement {
    Node base = Node{Node::Id::simple_statement};
    lex::Token identifier;
    Node *value;
};

struct Node::Invalid {
    Node base = Node{Node::Id::invalid};
    std::vector<lex::Token> context;
};

template <>
struct Node::Type<Node::Id::root> { using type = Node::Root; };
template <>
struct Node::Type<Node::Id::resource_external> { using type = Node::ResourceExternal; };
template <>
struct Node::Type<Node::Id::resource_raw_data> { using type = Node::ResourceRawData; };
template <>
struct Node::Type<Node::Id::literal> { using type = Node::Literal; };
template <>
struct Node::Type<Node::Id::binary_expression> { using type = Node::BinaryExpression; };
template <>
struct Node::Type<Node::Id::grouped_expression> { using type = Node::GroupedExpression; };
template <>
struct Node::Type<Node::Id::not_expression> { using type = Node::NotExpression; };
template <>
struct Node::Type<Node::Id::accelerators> { using type = Node::Accelerators; };
template <>
struct Node::Type<Node::Id::accelerator> { using type = Node::Accelerator; };
template <>
struct Node::Type<Node::Id::dialog> { using type = Node::Dialog; };
template <>
struct Node::Type<Node::Id::control_statement> { using type = Node::ControlStatement; };
template <>
struct Node::Type<Node::Id::toolbar> { using type = Node::Toolbar; };
template <>
struct Node::Type<Node::Id::menu> { using type = Node::Menu; };
template <>
struct Node::Type<Node::Id::menu_item> { using type = Node::MenuItem; };
template <>
struct Node::Type<Node::Id::menu_item_separator> { using type = Node::MenuItemSeparator; };
template <>
struct Node::Type<Node::Id::menu_item_ex> { using type = Node::MenuItemEx; };
template <>
struct Node::Type<Node::Id::popup> { using type = Node::Popup; };
template <>
struct Node::Type<Node::Id::popup_ex> { using type = Node::PopupEx; };
template <>
struct Node::Type<Node::Id::version_info> { using type = Node::VersionInfo; };
template <>
struct Node::Type<Node::Id::version_statement> { using type = Node::VersionStatement; };
template <>
struct Node::Type<Node::Id::block> { using type = Node::Block; };
template <>
struct Node::Type<Node::Id::block_value> { using type = Node::BlockValue; };
template <>
struct Node::Type<Node::Id::block_value_value> { using type = Node::BlockValueValue; };
template <>
struct Node::Type<Node::Id::string_table> { using type = Node::StringTable; };
template <>
struct Node::Type<Node::Id::string_table_string> { using type = Node::StringTableString; };
template <>
struct Node::Type<Node::Id::language_statement> { using type = Node::LanguageStatement; };
template <>
struct Node::Type<Node::Id::font_statement> { using type = Node::FontStatement; };
template <>
struct Node::Type<Node::Id::simple_statement> { using type = Node::SimpleStatement; };
template <>
struct Node::Type<Node::Id::invalid> { using type = Node::Invalid; };

} // namespace ast
} // namespace rc
