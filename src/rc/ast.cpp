#include "rc/ast.h"

#include <cstdarg>
#include <initializer_list>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace rc {
namespace ast {

namespace {

utils::Writer::Error writeF(utils::Writer *writer, const char *format, ...) {
    va_list args;
    va_start(args, format);
    va_list args_copy;
    va_copy(args_copy, args);
    int len = std::vsnprintf(nullptr, 0, format, args_copy);
    va_end(args_copy);
    if (len < 0) {
        va_end(args);
        return utils::Writer::Error::Ok;
    }
    std::vector<char> buffer(static_cast<size_t>(len) + 1);
    std::vsnprintf(buffer.data(), buffer.size(), format, args);
    va_end(args);
    return writer->writeAll(std::string_view(buffer.data(), static_cast<size_t>(len)));
}

utils::Writer::Error writeParts(utils::Writer *writer, std::initializer_list<std::string_view> parts) {
    for (std::string_view part : parts) {
        utils::Writer::Error err = writer->writeAll(part);
        if (err != utils::Writer::Error::Ok) return err;
    }
    return utils::Writer::Error::Ok;
}

utils::Writer::Error writeByte(utils::Writer *writer, char byte) {
    return writer->writeAll(std::string_view(&byte, 1));
}

utils::Writer::Error splatByteAll(utils::Writer *writer, char byte, size_t count) {
    for (size_t i = 0; i < count; i++) {
        utils::Writer::Error err = writeByte(writer, byte);
        if (err != utils::Writer::Error::Ok) return err;
    }
    return utils::Writer::Error::Ok;
}

const char *tokenIdName(lex::Token::Id id) {
    switch (id) {
    case lex::Token::Id::literal: return "literal";
    case lex::Token::Id::number: return "number";
    case lex::Token::Id::quoted_ascii_string: return "quoted_ascii_string";
    case lex::Token::Id::quoted_wide_string: return "quoted_wide_string";
    case lex::Token::Id::operator_: return "operator";
    case lex::Token::Id::begin: return "begin";
    case lex::Token::Id::end: return "end";
    case lex::Token::Id::comma: return "comma";
    case lex::Token::Id::open_paren: return "open_paren";
    case lex::Token::Id::close_paren: return "close_paren";
    case lex::Token::Id::preprocessor_command: return "preprocessor_command";
    case lex::Token::Id::invalid: return "invalid";
    case lex::Token::Id::eof: return "eof";
    }
    return "invalid";
}

const char *nodeIdName(Node::Id id) {
    switch (id) {
    case Node::Id::root: return "root";
    case Node::Id::resource_external: return "resource_external";
    case Node::Id::resource_raw_data: return "resource_raw_data";
    case Node::Id::literal: return "literal";
    case Node::Id::binary_expression: return "binary_expression";
    case Node::Id::grouped_expression: return "grouped_expression";
    case Node::Id::not_expression: return "not_expression";
    case Node::Id::accelerators: return "accelerators";
    case Node::Id::accelerator: return "accelerator";
    case Node::Id::dialog: return "dialog";
    case Node::Id::control_statement: return "control_statement";
    case Node::Id::toolbar: return "toolbar";
    case Node::Id::menu: return "menu";
    case Node::Id::menu_item: return "menu_item";
    case Node::Id::menu_item_separator: return "menu_item_separator";
    case Node::Id::menu_item_ex: return "menu_item_ex";
    case Node::Id::popup: return "popup";
    case Node::Id::popup_ex: return "popup_ex";
    case Node::Id::version_info: return "version_info";
    case Node::Id::version_statement: return "version_statement";
    case Node::Id::block: return "block";
    case Node::Id::block_value: return "block_value";
    case Node::Id::block_value_value: return "block_value_value";
    case Node::Id::string_table: return "string_table";
    case Node::Id::string_table_string: return "string_table_string";
    case Node::Id::language_statement: return "language_statement";
    case Node::Id::font_statement: return "font_statement";
    case Node::Id::simple_statement: return "simple_statement";
    case Node::Id::invalid: return "invalid";
    }
    return "invalid";
}

void freeNode(Node *node);

template <typename T>
void freeVector(std::vector<Node *> &nodes) {
    for (Node *node : nodes) freeNode(node);
    nodes.clear();
}

template <typename T>
void freeOptional(T *node) {
    if (node != nullptr) freeNode(node);
}

void freeNode(Node *node) {
    if (node == nullptr) return;
    switch (node->id) {
    case Node::Id::root: {
        Node::Root *n = reinterpret_cast<Node::Root *>(node);
        freeVector<Node::Root>(n->body);
        delete n;
        break;
    }
    case Node::Id::resource_external: {
        Node::ResourceExternal *n = reinterpret_cast<Node::ResourceExternal *>(node);
        freeNode(n->filename);
        delete n;
        break;
    }
    case Node::Id::resource_raw_data: {
        Node::ResourceRawData *n = reinterpret_cast<Node::ResourceRawData *>(node);
        freeVector<Node::ResourceRawData>(n->raw_data);
        delete n;
        break;
    }
    case Node::Id::literal: {
        delete reinterpret_cast<Node::Literal *>(node);
        break;
    }
    case Node::Id::binary_expression: {
        Node::BinaryExpression *n = reinterpret_cast<Node::BinaryExpression *>(node);
        freeNode(n->left);
        freeNode(n->right);
        delete n;
        break;
    }
    case Node::Id::grouped_expression: {
        Node::GroupedExpression *n = reinterpret_cast<Node::GroupedExpression *>(node);
        freeNode(n->expression);
        delete n;
        break;
    }
    case Node::Id::not_expression: {
        delete reinterpret_cast<Node::NotExpression *>(node);
        break;
    }
    case Node::Id::accelerators: {
        Node::Accelerators *n = reinterpret_cast<Node::Accelerators *>(node);
        freeVector<Node::Accelerators>(n->optional_statements);
        freeVector<Node::Accelerators>(n->accelerators);
        delete n;
        break;
    }
    case Node::Id::accelerator: {
        Node::Accelerator *n = reinterpret_cast<Node::Accelerator *>(node);
        freeNode(n->event);
        freeNode(n->idvalue);
        delete n;
        break;
    }
    case Node::Id::dialog: {
        Node::Dialog *n = reinterpret_cast<Node::Dialog *>(node);
        freeNode(n->x);
        freeNode(n->y);
        freeNode(n->width);
        freeNode(n->height);
        freeOptional(n->help_id);
        freeVector<Node::Dialog>(n->optional_statements);
        freeVector<Node::Dialog>(n->controls);
        delete n;
        break;
    }
    case Node::Id::control_statement: {
        Node::ControlStatement *n = reinterpret_cast<Node::ControlStatement *>(node);
        freeOptional(n->class_node);
        freeNode(n->id);
        freeNode(n->x);
        freeNode(n->y);
        freeNode(n->width);
        freeNode(n->height);
        freeOptional(n->style);
        freeOptional(n->exstyle);
        freeOptional(n->help_id);
        freeVector<Node::ControlStatement>(n->extra_data);
        delete n;
        break;
    }
    case Node::Id::toolbar: {
        Node::Toolbar *n = reinterpret_cast<Node::Toolbar *>(node);
        freeNode(n->button_width);
        freeNode(n->button_height);
        freeVector<Node::Toolbar>(n->buttons);
        delete n;
        break;
    }
    case Node::Id::menu: {
        Node::Menu *n = reinterpret_cast<Node::Menu *>(node);
        freeVector<Node::Menu>(n->optional_statements);
        freeOptional(n->help_id);
        freeVector<Node::Menu>(n->items);
        delete n;
        break;
    }
    case Node::Id::menu_item: {
        Node::MenuItem *n = reinterpret_cast<Node::MenuItem *>(node);
        freeNode(n->result);
        delete n;
        break;
    }
    case Node::Id::menu_item_separator: {
        delete reinterpret_cast<Node::MenuItemSeparator *>(node);
        break;
    }
    case Node::Id::menu_item_ex: {
        Node::MenuItemEx *n = reinterpret_cast<Node::MenuItemEx *>(node);
        freeOptional(n->id);
        freeOptional(n->type);
        freeOptional(n->state);
        delete n;
        break;
    }
    case Node::Id::popup: {
        Node::Popup *n = reinterpret_cast<Node::Popup *>(node);
        freeVector<Node::Popup>(n->items);
        delete n;
        break;
    }
    case Node::Id::popup_ex: {
        Node::PopupEx *n = reinterpret_cast<Node::PopupEx *>(node);
        freeOptional(n->id);
        freeOptional(n->type);
        freeOptional(n->state);
        freeOptional(n->help_id);
        freeVector<Node::PopupEx>(n->items);
        delete n;
        break;
    }
    case Node::Id::version_info: {
        Node::VersionInfo *n = reinterpret_cast<Node::VersionInfo *>(node);
        freeVector<Node::VersionInfo>(n->fixed_info);
        freeVector<Node::VersionInfo>(n->block_statements);
        delete n;
        break;
    }
    case Node::Id::version_statement: {
        Node::VersionStatement *n = reinterpret_cast<Node::VersionStatement *>(node);
        freeVector<Node::VersionStatement>(n->parts);
        delete n;
        break;
    }
    case Node::Id::block: {
        Node::Block *n = reinterpret_cast<Node::Block *>(node);
        freeVector<Node::Block>(n->values);
        freeVector<Node::Block>(n->children);
        delete n;
        break;
    }
    case Node::Id::block_value: {
        Node::BlockValue *n = reinterpret_cast<Node::BlockValue *>(node);
        freeVector<Node::BlockValue>(n->values);
        delete n;
        break;
    }
    case Node::Id::block_value_value: {
        Node::BlockValueValue *n = reinterpret_cast<Node::BlockValueValue *>(node);
        freeNode(n->expression);
        delete n;
        break;
    }
    case Node::Id::string_table: {
        Node::StringTable *n = reinterpret_cast<Node::StringTable *>(node);
        freeVector<Node::StringTable>(n->optional_statements);
        freeVector<Node::StringTable>(n->strings);
        delete n;
        break;
    }
    case Node::Id::string_table_string: {
        Node::StringTableString *n = reinterpret_cast<Node::StringTableString *>(node);
        freeNode(n->id);
        delete n;
        break;
    }
    case Node::Id::language_statement: {
        Node::LanguageStatement *n = reinterpret_cast<Node::LanguageStatement *>(node);
        freeNode(n->primary_language_id);
        freeNode(n->sublanguage_id);
        delete n;
        break;
    }
    case Node::Id::font_statement: {
        Node::FontStatement *n = reinterpret_cast<Node::FontStatement *>(node);
        freeNode(n->point_size);
        freeOptional(n->weight);
        freeOptional(n->italic);
        freeOptional(n->char_set);
        delete n;
        break;
    }
    case Node::Id::simple_statement: {
        Node::SimpleStatement *n = reinterpret_cast<Node::SimpleStatement *>(node);
        freeNode(n->value);
        delete n;
        break;
    }
    case Node::Id::invalid: {
        delete reinterpret_cast<Node::Invalid *>(node);
        break;
    }
    }
}

} // namespace

template <Node::Id id_value>
typename Node::Type<id_value>::type *Node::cast() {
    if (this->id == id_value) {
        return reinterpret_cast<typename Type<id_value>::type *>(this);
    }
    return nullptr;
}

template Node::Root *Node::cast<Node::Id::root>();
template Node::ResourceExternal *Node::cast<Node::Id::resource_external>();
template Node::ResourceRawData *Node::cast<Node::Id::resource_raw_data>();
template Node::Literal *Node::cast<Node::Id::literal>();
template Node::BinaryExpression *Node::cast<Node::Id::binary_expression>();
template Node::GroupedExpression *Node::cast<Node::Id::grouped_expression>();
template Node::NotExpression *Node::cast<Node::Id::not_expression>();
template Node::Accelerators *Node::cast<Node::Id::accelerators>();
template Node::Accelerator *Node::cast<Node::Id::accelerator>();
template Node::Dialog *Node::cast<Node::Id::dialog>();
template Node::ControlStatement *Node::cast<Node::Id::control_statement>();
template Node::Toolbar *Node::cast<Node::Id::toolbar>();
template Node::Menu *Node::cast<Node::Id::menu>();
template Node::MenuItem *Node::cast<Node::Id::menu_item>();
template Node::MenuItemSeparator *Node::cast<Node::Id::menu_item_separator>();
template Node::MenuItemEx *Node::cast<Node::Id::menu_item_ex>();
template Node::Popup *Node::cast<Node::Id::popup>();
template Node::PopupEx *Node::cast<Node::Id::popup_ex>();
template Node::VersionInfo *Node::cast<Node::Id::version_info>();
template Node::VersionStatement *Node::cast<Node::Id::version_statement>();
template Node::Block *Node::cast<Node::Id::block>();
template Node::BlockValue *Node::cast<Node::Id::block_value>();
template Node::BlockValueValue *Node::cast<Node::Id::block_value_value>();
template Node::StringTable *Node::cast<Node::Id::string_table>();
template Node::StringTableString *Node::cast<Node::Id::string_table_string>();
template Node::LanguageStatement *Node::cast<Node::Id::language_statement>();
template Node::FontStatement *Node::cast<Node::Id::font_statement>();
template Node::SimpleStatement *Node::cast<Node::Id::simple_statement>();
template Node::Invalid *Node::cast<Node::Id::invalid>();

bool Node::ControlStatement::isUserDefined() const {
    return class_node != nullptr;
}

bool Node::isNumberExpression() const {
    switch (id) {
    case Id::literal: {
        const Literal *literal = reinterpret_cast<const Literal *>(this);
        return literal->token.id == lex::Token::Id::number;
    }
    case Id::binary_expression:
    case Id::grouped_expression:
    case Id::not_expression:
        return true;
    default:
        return false;
    }
}

bool Node::isStringLiteral() const {
    switch (id) {
    case Id::literal: {
        const Literal *literal = reinterpret_cast<const Literal *>(this);
        return literal->token.id == lex::Token::Id::quoted_ascii_string ||
               literal->token.id == lex::Token::Id::quoted_wide_string;
    }
    default:
        return false;
    }
}

lex::Token Node::getFirstToken() const {
    switch (id) {
    case Id::root:
        break;
    case Id::resource_external: {
        const ResourceExternal *casted = reinterpret_cast<const ResourceExternal *>(this);
        return casted->id;
    }
    case Id::resource_raw_data: {
        const ResourceRawData *casted = reinterpret_cast<const ResourceRawData *>(this);
        return casted->id;
    }
    case Id::literal: {
        const Literal *casted = reinterpret_cast<const Literal *>(this);
        return casted->token;
    }
    case Id::binary_expression: {
        const BinaryExpression *casted = reinterpret_cast<const BinaryExpression *>(this);
        return casted->left->getFirstToken();
    }
    case Id::grouped_expression: {
        const GroupedExpression *casted = reinterpret_cast<const GroupedExpression *>(this);
        return casted->open_token;
    }
    case Id::not_expression: {
        const NotExpression *casted = reinterpret_cast<const NotExpression *>(this);
        return casted->not_token;
    }
    case Id::accelerators: {
        const Accelerators *casted = reinterpret_cast<const Accelerators *>(this);
        return casted->id;
    }
    case Id::accelerator: {
        const Accelerator *casted = reinterpret_cast<const Accelerator *>(this);
        return casted->event->getFirstToken();
    }
    case Id::dialog: {
        const Dialog *casted = reinterpret_cast<const Dialog *>(this);
        return casted->id;
    }
    case Id::control_statement: {
        const ControlStatement *casted = reinterpret_cast<const ControlStatement *>(this);
        return casted->type;
    }
    case Id::toolbar: {
        const Toolbar *casted = reinterpret_cast<const Toolbar *>(this);
        return casted->id;
    }
    case Id::menu: {
        const Menu *casted = reinterpret_cast<const Menu *>(this);
        return casted->id;
    }
    case Id::menu_item: {
        const MenuItem *casted = reinterpret_cast<const MenuItem *>(this);
        return casted->menuitem;
    }
    case Id::menu_item_separator: {
        const MenuItemSeparator *casted = reinterpret_cast<const MenuItemSeparator *>(this);
        return casted->menuitem;
    }
    case Id::menu_item_ex: {
        const MenuItemEx *casted = reinterpret_cast<const MenuItemEx *>(this);
        return casted->menuitem;
    }
    case Id::popup: {
        const Popup *casted = reinterpret_cast<const Popup *>(this);
        return casted->popup;
    }
    case Id::popup_ex: {
        const PopupEx *casted = reinterpret_cast<const PopupEx *>(this);
        return casted->popup;
    }
    case Id::version_info: {
        const VersionInfo *casted = reinterpret_cast<const VersionInfo *>(this);
        return casted->id;
    }
    case Id::version_statement: {
        const VersionStatement *casted = reinterpret_cast<const VersionStatement *>(this);
        return casted->type;
    }
    case Id::block: {
        const Block *casted = reinterpret_cast<const Block *>(this);
        return casted->identifier;
    }
    case Id::block_value: {
        const BlockValue *casted = reinterpret_cast<const BlockValue *>(this);
        return casted->identifier;
    }
    case Id::block_value_value: {
        const BlockValueValue *casted = reinterpret_cast<const BlockValueValue *>(this);
        return casted->expression->getFirstToken();
    }
    case Id::string_table: {
        const StringTable *casted = reinterpret_cast<const StringTable *>(this);
        return casted->type;
    }
    case Id::string_table_string: {
        const StringTableString *casted = reinterpret_cast<const StringTableString *>(this);
        return casted->id->getFirstToken();
    }
    case Id::language_statement: {
        const LanguageStatement *casted = reinterpret_cast<const LanguageStatement *>(this);
        return casted->language_token;
    }
    case Id::font_statement: {
        const FontStatement *casted = reinterpret_cast<const FontStatement *>(this);
        return casted->identifier;
    }
    case Id::simple_statement: {
        const SimpleStatement *casted = reinterpret_cast<const SimpleStatement *>(this);
        return casted->identifier;
    }
    case Id::invalid: {
        const Invalid *casted = reinterpret_cast<const Invalid *>(this);
        return casted->context[0];
    }
    }
    return lex::Token{};
}

lex::Token Node::getLastToken() const {
    switch (id) {
    case Id::root:
        break;
    case Id::resource_external: {
        const ResourceExternal *casted = reinterpret_cast<const ResourceExternal *>(this);
        return casted->filename->getLastToken();
    }
    case Id::resource_raw_data: {
        const ResourceRawData *casted = reinterpret_cast<const ResourceRawData *>(this);
        return casted->end_token;
    }
    case Id::literal: {
        const Literal *casted = reinterpret_cast<const Literal *>(this);
        return casted->token;
    }
    case Id::binary_expression: {
        const BinaryExpression *casted = reinterpret_cast<const BinaryExpression *>(this);
        return casted->right->getLastToken();
    }
    case Id::grouped_expression: {
        const GroupedExpression *casted = reinterpret_cast<const GroupedExpression *>(this);
        return casted->close_token;
    }
    case Id::not_expression: {
        const NotExpression *casted = reinterpret_cast<const NotExpression *>(this);
        return casted->number_token;
    }
    case Id::accelerators: {
        const Accelerators *casted = reinterpret_cast<const Accelerators *>(this);
        return casted->end_token;
    }
    case Id::accelerator: {
        const Accelerator *casted = reinterpret_cast<const Accelerator *>(this);
        if (!casted->type_and_options.empty()) return casted->type_and_options[casted->type_and_options.size() - 1];
        return casted->idvalue->getLastToken();
    }
    case Id::dialog: {
        const Dialog *casted = reinterpret_cast<const Dialog *>(this);
        return casted->end_token;
    }
    case Id::control_statement: {
        const ControlStatement *casted = reinterpret_cast<const ControlStatement *>(this);
        if (casted->extra_data_end.has_value()) return *casted->extra_data_end;
        if (casted->help_id != nullptr) return casted->help_id->getLastToken();
        if (casted->exstyle != nullptr) return casted->exstyle->getLastToken();
        if (!casted->isUserDefined()) {
            if (casted->style != nullptr) return casted->style->getLastToken();
        }
        return casted->height->getLastToken();
    }
    case Id::toolbar: {
        const Toolbar *casted = reinterpret_cast<const Toolbar *>(this);
        return casted->end_token;
    }
    case Id::menu: {
        const Menu *casted = reinterpret_cast<const Menu *>(this);
        return casted->end_token;
    }
    case Id::menu_item: {
        const MenuItem *casted = reinterpret_cast<const MenuItem *>(this);
        if (!casted->option_list.empty()) return casted->option_list[casted->option_list.size() - 1];
        return casted->result->getLastToken();
    }
    case Id::menu_item_separator: {
        const MenuItemSeparator *casted = reinterpret_cast<const MenuItemSeparator *>(this);
        return casted->separator;
    }
    case Id::menu_item_ex: {
        const MenuItemEx *casted = reinterpret_cast<const MenuItemEx *>(this);
        if (casted->state != nullptr) return casted->state->getLastToken();
        if (casted->type != nullptr) return casted->type->getLastToken();
        if (casted->id != nullptr) return casted->id->getLastToken();
        return casted->text;
    }
    case Id::popup: {
        const Popup *casted = reinterpret_cast<const Popup *>(this);
        return casted->end_token;
    }
    case Id::popup_ex: {
        const PopupEx *casted = reinterpret_cast<const PopupEx *>(this);
        return casted->end_token;
    }
    case Id::version_info: {
        const VersionInfo *casted = reinterpret_cast<const VersionInfo *>(this);
        return casted->end_token;
    }
    case Id::version_statement: {
        const VersionStatement *casted = reinterpret_cast<const VersionStatement *>(this);
        return casted->parts[casted->parts.size() - 1]->getLastToken();
    }
    case Id::block: {
        const Block *casted = reinterpret_cast<const Block *>(this);
        return casted->end_token;
    }
    case Id::block_value: {
        const BlockValue *casted = reinterpret_cast<const BlockValue *>(this);
        if (!casted->values.empty()) return casted->values[casted->values.size() - 1]->getLastToken();
        return casted->key;
    }
    case Id::block_value_value: {
        const BlockValueValue *casted = reinterpret_cast<const BlockValueValue *>(this);
        return casted->expression->getLastToken();
    }
    case Id::string_table: {
        const StringTable *casted = reinterpret_cast<const StringTable *>(this);
        return casted->end_token;
    }
    case Id::string_table_string: {
        const StringTableString *casted = reinterpret_cast<const StringTableString *>(this);
        return casted->string;
    }
    case Id::language_statement: {
        const LanguageStatement *casted = reinterpret_cast<const LanguageStatement *>(this);
        return casted->sublanguage_id->getLastToken();
    }
    case Id::font_statement: {
        const FontStatement *casted = reinterpret_cast<const FontStatement *>(this);
        if (casted->char_set != nullptr) return casted->char_set->getLastToken();
        if (casted->italic != nullptr) return casted->italic->getLastToken();
        if (casted->weight != nullptr) return casted->weight->getLastToken();
        return casted->typeface;
    }
    case Id::simple_statement: {
        const SimpleStatement *casted = reinterpret_cast<const SimpleStatement *>(this);
        return casted->value->getLastToken();
    }
    case Id::invalid: {
        const Invalid *casted = reinterpret_cast<const Invalid *>(this);
        return casted->context[casted->context.size() - 1];
    }
    }
    return lex::Token{};
}

utils::Writer::Error Node::dump(const Tree *tree, utils::Writer *writer, size_t indent) const {
    utils::Writer::Error err = splatByteAll(writer, ' ', indent);
    if (err != utils::Writer::Error::Ok) return err;
    err = writer->writeAll(nodeIdName(id));
    if (err != utils::Writer::Error::Ok) return err;
    switch (id) {
    case Id::root: {
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        const Root *root = reinterpret_cast<const Root *>(this);
        for (const Node *body_node : root->body) {
            err = body_node->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        break;
    }
    case Id::resource_external: {
        const ResourceExternal *resource = reinterpret_cast<const ResourceExternal *>(this);
        err = writeParts(writer, {" ", resource->id.slice(tree->source), " ", resource->type.slice(tree->source)});
        if (err == utils::Writer::Error::Ok) {
            err = writeF(writer, " [%zu common_resource_attributes]\n",
                resource->common_resource_attributes.size());
        }
        if (err != utils::Writer::Error::Ok) return err;
        err = resource->filename->dump(tree, writer, indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::resource_raw_data: {
        const ResourceRawData *resource = reinterpret_cast<const ResourceRawData *>(this);
        err = writeParts(writer, {" ", resource->id.slice(tree->source), " ", resource->type.slice(tree->source)});
        if (err == utils::Writer::Error::Ok) {
            err = writeF(writer, " [%zu common_resource_attributes] raw data: %zu\n",
                resource->common_resource_attributes.size(), resource->raw_data.size());
        }
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *data_expression : resource->raw_data) {
            err = data_expression->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        break;
    }
    case Id::literal: {
        const Literal *literal = reinterpret_cast<const Literal *>(this);
        err = writer->writeAll(" ");
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(literal->token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::binary_expression: {
        const BinaryExpression *binary = reinterpret_cast<const BinaryExpression *>(this);
        err = writer->writeAll(" ");
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(binary->operator_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        err = binary->left->dump(tree, writer, indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        err = binary->right->dump(tree, writer, indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::grouped_expression: {
        const GroupedExpression *grouped = reinterpret_cast<const GroupedExpression *>(this);
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(grouped->open_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        err = grouped->expression->dump(tree, writer, indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(grouped->close_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::not_expression: {
        const NotExpression *not_node = reinterpret_cast<const NotExpression *>(this);
        err = writer->writeAll(" ");
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(not_node->not_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(" ");
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(not_node->number_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::accelerators: {
        const Accelerators *accelerators = reinterpret_cast<const Accelerators *>(this);
        err = writeParts(writer, {" ", accelerators->id.slice(tree->source), " ", accelerators->type.slice(tree->source)});
        if (err == utils::Writer::Error::Ok) {
            err = writeF(writer, " [%zu common_resource_attributes]\n",
                accelerators->common_resource_attributes.size());
        }
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *statement : accelerators->optional_statements) {
            err = statement->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(accelerators->begin_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *accelerator : accelerators->accelerators) {
            err = accelerator->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(accelerators->end_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::accelerator: {
        const Accelerator *accelerator = reinterpret_cast<const Accelerator *>(this);
        for (size_t i = 0; i < accelerator->type_and_options.size(); i++) {
            if (i != 0) {
                err = writer->writeAll(",");
                if (err != utils::Writer::Error::Ok) return err;
            }
            err = writeByte(writer, ' ');
            if (err != utils::Writer::Error::Ok) return err;
            err = writer->writeAll(accelerator->type_and_options[i].slice(tree->source));
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        err = accelerator->event->dump(tree, writer, indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        err = accelerator->idvalue->dump(tree, writer, indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::dialog: {
        const Dialog *dialog = reinterpret_cast<const Dialog *>(this);
        err = writeParts(writer, {" ", dialog->id.slice(tree->source), " ", dialog->type.slice(tree->source)});
        if (err == utils::Writer::Error::Ok) {
            err = writeF(writer, " [%zu common_resource_attributes]\n",
                dialog->common_resource_attributes.size());
        }
        if (err != utils::Writer::Error::Ok) return err;
        struct Arg {
            const char *name;
            const Node *node;
        };
        const Arg args[] = {{"x", dialog->x}, {"y", dialog->y}, {"width", dialog->width}, {"height", dialog->height}};
        for (const Arg &arg : args) {
            err = splatByteAll(writer, ' ', indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
            err = writeF(writer, "%s:\n", arg.name);
            if (err != utils::Writer::Error::Ok) return err;
            err = arg.node->dump(tree, writer, indent + 2);
            if (err != utils::Writer::Error::Ok) return err;
        }
        if (dialog->help_id != nullptr) {
            err = splatByteAll(writer, ' ', indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
            err = writer->writeAll("help_id:\n");
            if (err != utils::Writer::Error::Ok) return err;
            err = dialog->help_id->dump(tree, writer, indent + 2);
            if (err != utils::Writer::Error::Ok) return err;
        }
        for (const Node *statement : dialog->optional_statements) {
            err = statement->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(dialog->begin_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *control : dialog->controls) {
            err = control->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(dialog->end_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::control_statement: {
        const ControlStatement *control = reinterpret_cast<const ControlStatement *>(this);
        err = writeParts(writer, {" ", control->type.slice(tree->source)});
        if (err != utils::Writer::Error::Ok) return err;
        if (control->text.has_value()) {
            err = writeParts(writer, {" text: ", control->text->slice(tree->source)});
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = writeByte(writer, '\n');
        if (err != utils::Writer::Error::Ok) return err;
        if (control->class_node != nullptr) {
            err = splatByteAll(writer, ' ', indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
            err = writer->writeAll("class:\n");
            if (err != utils::Writer::Error::Ok) return err;
            err = control->class_node->dump(tree, writer, indent + 2);
            if (err != utils::Writer::Error::Ok) return err;
        }
        {
            struct Arg {
                const char *name;
                const Node *node;
            };
            const Arg args[] = {
                {"id", control->id},
                {"x", control->x},
                {"y", control->y},
                {"width", control->width},
                {"height", control->height},
            };
            for (const Arg &arg : args) {
                err = splatByteAll(writer, ' ', indent + 1);
                if (err != utils::Writer::Error::Ok) return err;
                err = writeF(writer, "%s:\n", arg.name);
                if (err != utils::Writer::Error::Ok) return err;
                err = arg.node->dump(tree, writer, indent + 2);
                if (err != utils::Writer::Error::Ok) return err;
            }
        }
        {
            struct Arg {
                const char *name;
                const Node *node;
            };
            const Arg args[] = {
                {"style", control->style},
                {"exstyle", control->exstyle},
                {"help_id", control->help_id},
            };
            for (const Arg &arg : args) {
                if (arg.node != nullptr) {
                    err = splatByteAll(writer, ' ', indent + 1);
                    if (err != utils::Writer::Error::Ok) return err;
                    err = writeF(writer, "%s:\n", arg.name);
                    if (err != utils::Writer::Error::Ok) return err;
                    err = arg.node->dump(tree, writer, indent + 2);
                    if (err != utils::Writer::Error::Ok) return err;
                }
            }
        }
        if (control->extra_data_begin.has_value()) {
            err = splatByteAll(writer, ' ', indent);
            if (err != utils::Writer::Error::Ok) return err;
            err = writer->writeAll(control->extra_data_begin->slice(tree->source));
            if (err != utils::Writer::Error::Ok) return err;
            err = writer->writeAll("\n");
            if (err != utils::Writer::Error::Ok) return err;
            for (const Node *data_node : control->extra_data) {
                err = data_node->dump(tree, writer, indent + 1);
                if (err != utils::Writer::Error::Ok) return err;
            }
            err = splatByteAll(writer, ' ', indent);
            if (err != utils::Writer::Error::Ok) return err;
            err = writer->writeAll(control->extra_data_end->slice(tree->source));
            if (err != utils::Writer::Error::Ok) return err;
            err = writer->writeAll("\n");
            if (err != utils::Writer::Error::Ok) return err;
        }
        break;
    }
    case Id::toolbar: {
        const Toolbar *toolbar = reinterpret_cast<const Toolbar *>(this);
        err = writeParts(writer, {" ", toolbar->id.slice(tree->source), " ", toolbar->type.slice(tree->source)});
        if (err == utils::Writer::Error::Ok) {
            err = writeF(writer, " [%zu common_resource_attributes]\n",
                toolbar->common_resource_attributes.size());
        }
        if (err != utils::Writer::Error::Ok) return err;
        struct Arg {
            const char *name;
            const Node *node;
        };
        const Arg args[] = {{"button_width", toolbar->button_width}, {"button_height", toolbar->button_height}};
        for (const Arg &arg : args) {
            err = splatByteAll(writer, ' ', indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
            err = writeF(writer, "%s:\n", arg.name);
            if (err != utils::Writer::Error::Ok) return err;
            err = arg.node->dump(tree, writer, indent + 2);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(toolbar->begin_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *button_or_sep : toolbar->buttons) {
            err = button_or_sep->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(toolbar->end_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::menu: {
        const Menu *menu = reinterpret_cast<const Menu *>(this);
        err = writeParts(writer, {" ", menu->id.slice(tree->source), " ", menu->type.slice(tree->source)});
        if (err == utils::Writer::Error::Ok) {
            err = writeF(writer, " [%zu common_resource_attributes]\n",
                menu->common_resource_attributes.size());
        }
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *statement : menu->optional_statements) {
            err = statement->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        if (menu->help_id != nullptr) {
            err = splatByteAll(writer, ' ', indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
            err = writer->writeAll("help_id:\n");
            if (err != utils::Writer::Error::Ok) return err;
            err = menu->help_id->dump(tree, writer, indent + 2);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(menu->begin_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *item : menu->items) {
            err = item->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(menu->end_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::menu_item: {
        const MenuItem *menu_item = reinterpret_cast<const MenuItem *>(this);
        err = writeParts(writer, {" ", menu_item->menuitem.slice(tree->source), " ", menu_item->text.slice(tree->source)});
        if (err == utils::Writer::Error::Ok) {
            err = writeF(writer, " [%zu options]\n", menu_item->option_list.size());
        }
        if (err != utils::Writer::Error::Ok) return err;
        err = menu_item->result->dump(tree, writer, indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::menu_item_separator: {
        const MenuItemSeparator *menu_item = reinterpret_cast<const MenuItemSeparator *>(this);
        err = writeParts(writer, {" ", menu_item->menuitem.slice(tree->source), " ", menu_item->separator.slice(tree->source), "\n"});
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::menu_item_ex: {
        const MenuItemEx *menu_item = reinterpret_cast<const MenuItemEx *>(this);
        err = writeParts(writer, {" ", menu_item->menuitem.slice(tree->source), " ", menu_item->text.slice(tree->source), "\n"});
        if (err != utils::Writer::Error::Ok) return err;
        struct Arg {
            const char *name;
            const Node *node;
        };
        const Arg args[] = {{"id", menu_item->id}, {"type", menu_item->type}, {"state", menu_item->state}};
        for (const Arg &arg : args) {
            if (arg.node != nullptr) {
                err = splatByteAll(writer, ' ', indent + 1);
                if (err != utils::Writer::Error::Ok) return err;
                err = writeF(writer, "%s:\n", arg.name);
                if (err != utils::Writer::Error::Ok) return err;
                err = arg.node->dump(tree, writer, indent + 2);
                if (err != utils::Writer::Error::Ok) return err;
            }
        }
        break;
    }
    case Id::popup: {
        const Popup *popup = reinterpret_cast<const Popup *>(this);
        err = writeParts(writer, {" ", popup->popup.slice(tree->source), " ", popup->text.slice(tree->source)});
        if (err == utils::Writer::Error::Ok) {
            err = writeF(writer, " [%zu options]\n", popup->option_list.size());
        }
        if (err != utils::Writer::Error::Ok) return err;
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(popup->begin_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *item : popup->items) {
            err = item->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(popup->end_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::popup_ex: {
        const PopupEx *popup = reinterpret_cast<const PopupEx *>(this);
        err = writeParts(writer, {" ", popup->popup.slice(tree->source), " ", popup->text.slice(tree->source), "\n"});
        if (err != utils::Writer::Error::Ok) return err;
        struct Arg {
            const char *name;
            const Node *node;
        };
        const Arg args[] = {
            {"id", popup->id},
            {"type", popup->type},
            {"state", popup->state},
            {"help_id", popup->help_id},
        };
        for (const Arg &arg : args) {
            if (arg.node != nullptr) {
                err = splatByteAll(writer, ' ', indent + 1);
                if (err != utils::Writer::Error::Ok) return err;
                err = writeF(writer, "%s:\n", arg.name);
                if (err != utils::Writer::Error::Ok) return err;
                err = arg.node->dump(tree, writer, indent + 2);
                if (err != utils::Writer::Error::Ok) return err;
            }
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(popup->begin_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *item : popup->items) {
            err = item->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(popup->end_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::version_info: {
        const VersionInfo *version_info = reinterpret_cast<const VersionInfo *>(this);
        err = writeParts(writer, {" ", version_info->id.slice(tree->source), " ", version_info->versioninfo.slice(tree->source)});
        if (err == utils::Writer::Error::Ok) {
            err = writeF(writer, " [%zu common_resource_attributes]\n",
                version_info->common_resource_attributes.size());
        }
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *fixed_info : version_info->fixed_info) {
            err = fixed_info->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(version_info->begin_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *block : version_info->block_statements) {
            err = block->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(version_info->end_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::version_statement: {
        const VersionStatement *version_statement = reinterpret_cast<const VersionStatement *>(this);
        err = writeParts(writer, {" ", version_statement->type.slice(tree->source), "\n"});
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *part : version_statement->parts) {
            err = part->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        break;
    }
    case Id::block: {
        const Block *block = reinterpret_cast<const Block *>(this);
        err = writeParts(writer, {" ", block->identifier.slice(tree->source), " ", block->key.slice(tree->source), "\n"});
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *value : block->values) {
            err = value->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(block->begin_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *child : block->children) {
            err = child->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(block->end_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::block_value: {
        const BlockValue *block_value = reinterpret_cast<const BlockValue *>(this);
        err = writeParts(writer, {" ", block_value->identifier.slice(tree->source), " ", block_value->key.slice(tree->source), "\n"});
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *value : block_value->values) {
            err = value->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        break;
    }
    case Id::block_value_value: {
        const BlockValueValue *block_value = reinterpret_cast<const BlockValueValue *>(this);
        if (block_value->trailing_comma) {
            err = writer->writeAll(" ,");
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        err = block_value->expression->dump(tree, writer, indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::string_table: {
        const StringTable *string_table = reinterpret_cast<const StringTable *>(this);
        err = writeParts(writer, {" ", string_table->type.slice(tree->source)});
        if (err == utils::Writer::Error::Ok) {
            err = writeF(writer, " [%zu common_resource_attributes]\n",
                string_table->common_resource_attributes.size());
        }
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *statement : string_table->optional_statements) {
            err = statement->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(string_table->begin_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        for (const Node *string : string_table->strings) {
            err = string->dump(tree, writer, indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
        }
        err = splatByteAll(writer, ' ', indent);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll(string_table->end_token.slice(tree->source));
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::string_table_string: {
        err = writer->writeAll("\n");
        if (err != utils::Writer::Error::Ok) return err;
        const StringTableString *string = reinterpret_cast<const StringTableString *>(this);
        err = string->id->dump(tree, writer, indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        err = splatByteAll(writer, ' ', indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        err = writeParts(writer, {string->string.slice(tree->source), "\n"});
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::language_statement: {
        const LanguageStatement *language = reinterpret_cast<const LanguageStatement *>(this);
        err = writeParts(writer, {" ", language->language_token.slice(tree->source), "\n"});
        if (err != utils::Writer::Error::Ok) return err;
        err = language->primary_language_id->dump(tree, writer, indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        err = language->sublanguage_id->dump(tree, writer, indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::font_statement: {
        const FontStatement *font = reinterpret_cast<const FontStatement *>(this);
        err = writeParts(writer, {" ", font->identifier.slice(tree->source), " typeface: ", font->typeface.slice(tree->source), "\n"});
        if (err != utils::Writer::Error::Ok) return err;
        err = splatByteAll(writer, ' ', indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        err = writer->writeAll("point_size:\n");
        if (err != utils::Writer::Error::Ok) return err;
        err = font->point_size->dump(tree, writer, indent + 2);
        if (err != utils::Writer::Error::Ok) return err;
        struct Arg {
            const char *name;
            const Node *node;
        };
        const Arg args[] = {{"weight", font->weight}, {"italic", font->italic}, {"char_set", font->char_set}};
        for (const Arg &arg : args) {
            if (arg.node != nullptr) {
                err = splatByteAll(writer, ' ', indent + 1);
                if (err != utils::Writer::Error::Ok) return err;
                err = writeF(writer, "%s:\n", arg.name);
                if (err != utils::Writer::Error::Ok) return err;
                err = arg.node->dump(tree, writer, indent + 2);
                if (err != utils::Writer::Error::Ok) return err;
            }
        }
        break;
    }
    case Id::simple_statement: {
        const SimpleStatement *statement = reinterpret_cast<const SimpleStatement *>(this);
        err = writeParts(writer, {" ", statement->identifier.slice(tree->source), "\n"});
        if (err != utils::Writer::Error::Ok) return err;
        err = statement->value->dump(tree, writer, indent + 1);
        if (err != utils::Writer::Error::Ok) return err;
        break;
    }
    case Id::invalid: {
        const Invalid *invalid = reinterpret_cast<const Invalid *>(this);
        err = writeF(writer, " context.len: %zu\n", invalid->context.size());
        if (err != utils::Writer::Error::Ok) return err;
        for (const lex::Token &context_token : invalid->context) {
            err = splatByteAll(writer, ' ', indent + 1);
            if (err != utils::Writer::Error::Ok) return err;
            std::string_view slice = context_token.slice(tree->source);
            err = writeParts(writer, {tokenIdName(context_token.id), ":", slice, "\n"});
            if (err != utils::Writer::Error::Ok) return err;
        }
        break;
    }
    }
    return err;
}

CodePageLookup CodePageLookup::init(code_pages::SupportedCodePage default_code_page) {
    CodePageLookup lookup;
    lookup.default_code_page = default_code_page;
    return lookup;
}

void CodePageLookup::deinit() {
    lookup.clear();
}

AllocatorError CodePageLookup::setForLineNum(size_t line_num, code_pages::SupportedCodePage code_page) {
    size_t index = line_num - 1;
    if (index >= lookup.size()) {
        size_t new_size = line_num;
        size_t missing_lines_start_index = lookup.size();
        lookup.resize(new_size);
        code_pages::SupportedCodePage fill_value = missing_lines_start_index > 0
            ? lookup[missing_lines_start_index - 1]
            : default_code_page;
        for (size_t i = missing_lines_start_index; i < new_size - 1; i++) {
            lookup[i] = fill_value;
        }
    }
    lookup[index] = code_page;
    return AllocatorError::Ok;
}

AllocatorError CodePageLookup::setForToken(lex::Token token, code_pages::SupportedCodePage code_page) {
    return setForLineNum(token.line_number, code_page);
}

code_pages::SupportedCodePage CodePageLookup::getForLineNum(size_t line_num) const {
    return lookup[line_num - 1];
}

code_pages::SupportedCodePage CodePageLookup::getForToken(lex::Token token) const {
    return getForLineNum(token.line_number);
}

void Tree::deinit() {
    input_code_pages.deinit();
    output_code_pages.deinit();
    freeNode(node);
    node = nullptr;
}

Node::Root *Tree::root() {
    return reinterpret_cast<Node::Root *>(node);
}

utils::Writer::Error Tree::dump(utils::Writer *writer) const {
    return node->dump(this, writer, 0);
}

} // namespace ast
} // namespace rc
