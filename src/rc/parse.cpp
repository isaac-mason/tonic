#include "rc/parse.h"

#include <array>
#include <cassert>
#include <cstdint>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "rc/ast.h"
#include "rc/code_pages.h"
#include "rc/compile.h"
#include "rc/errors.h"
#include "rc/lex.h"
#include "rc/literals.h"
#include "rc/rc.h"
#include "rc/res.h"
#include "rc/utils.h"

namespace rc {
namespace parse {

namespace {

enum class NotAllowed {
    not_allowed,
    not_disallowed,
};

/// Reproduces res.NameOrOrdinal.maybeOrdinalFromString's presence check.
bool hasCommonResourceAttribute(std::string_view slice) {
    for (const rc::StaticStringMapEntry<rc::CommonResourceAttributes> &entry : rc::CommonResourceAttributes_map) {
        if (utils::asciiEqlIgnoreCase(slice, entry.key)) return true;
    }
    return false;
}

/// Reproduces std.StaticStringMapWithEql(rc.rc::OptionalStatements, eqlAsciiIgnoreCase).get.
std::optional<rc::OptionalStatements> lookupOptionalStatement(std::string_view slice) {
    for (const rc::StaticStringMapEntry<rc::OptionalStatements> &entry : rc::OptionalStatements_map) {
        if (utils::asciiEqlIgnoreCase(slice, entry.key)) return entry.value;
    }
    return std::nullopt;
}

/// Reproduces std.StaticStringMapWithEql(rc.rc::OptionalStatements, eqlAsciiIgnoreCase).get for dialog_map.
std::optional<rc::OptionalStatements> lookupOptionalStatementDialog(std::string_view slice) {
    for (const rc::StaticStringMapEntry<rc::OptionalStatements> &entry : rc::OptionalStatements_dialog_map) {
        if (utils::asciiEqlIgnoreCase(slice, entry.key)) return entry.value;
    }
    return std::nullopt;
}

/// Reproduces std.StaticStringMapWithEql(rc.rc::Control, eqlAsciiIgnoreCase).get.
std::optional<rc::Control> lookupControl(std::string_view slice) {
    for (const rc::StaticStringMapEntry<rc::Control> &entry : rc::Control_map) {
        if (utils::asciiEqlIgnoreCase(slice, entry.key)) return entry.value;
    }
    return std::nullopt;
}

/// Reproduces std.StaticStringMapWithEql(rc.rc::ControlClass, eqlAsciiIgnoreCase).has.
bool hasControlClass(std::string_view slice) {
    for (const std::pair<std::string_view, res::ControlClass> &entry : rc::ControlClass::map) {
        if (utils::asciiEqlIgnoreCase(slice, entry.first)) return true;
    }
    return false;
}

/// Reproduces std.StaticStringMapWithEql(rc.rc::MenuItem.Option, eqlAsciiIgnoreCase).has.
bool hasMenuItemOption(std::string_view slice) {
    for (const rc::StaticStringMapEntry<rc::MenuItemOption> &entry : rc::MenuItemOption_map) {
        if (utils::asciiEqlIgnoreCase(slice, entry.key)) return true;
    }
    return false;
}

/// Reproduces std.StaticStringMapWithEql(rc.rc::ToolbarButton, eqlAsciiIgnoreCase).get.
std::optional<rc::ToolbarButton> lookupToolbarButton(std::string_view slice) {
    for (const rc::StaticStringMapEntry<rc::ToolbarButton> &entry : rc::ToolbarButton_map) {
        if (utils::asciiEqlIgnoreCase(slice, entry.key)) return entry.value;
    }
    return std::nullopt;
}

/// Reproduces std.StaticStringMapWithEql(rc.rc::MenuItem, eqlAsciiIgnoreCase).get.
std::optional<rc::MenuItem> lookupMenuItem(std::string_view slice) {
    for (const rc::StaticStringMapEntry<rc::MenuItem> &entry : rc::MenuItem_map) {
        if (utils::asciiEqlIgnoreCase(slice, entry.key)) return entry.value;
    }
    return std::nullopt;
}

/// Reproduces std.StaticStringMapWithEql(rc.rc::VersionInfo, eqlAsciiIgnoreCase).get.
std::optional<rc::VersionInfo> lookupVersionInfo(std::string_view slice) {
    for (const rc::StaticStringMapEntry<rc::VersionInfo> &entry : rc::VersionInfo_map) {
        if (utils::asciiEqlIgnoreCase(slice, entry.key)) return entry.value;
    }
    return std::nullopt;
}

/// Reproduces std.StaticStringMapWithEql(rc.rc::VersionBlock, eqlAsciiIgnoreCase).get.
std::optional<rc::VersionBlock> lookupVersionBlock(std::string_view slice) {
    for (const rc::StaticStringMapEntry<rc::VersionBlock> &entry : rc::VersionBlock_map) {
        if (utils::asciiEqlIgnoreCase(slice, entry.key)) return entry.value;
    }
    return std::nullopt;
}

/// Reproduces std.StaticStringMapWithEql(rc.rc::TopLevelKeywords, eqlAsciiIgnoreCase).get.
std::optional<rc::TopLevelKeywords> lookupTopLevelKeyword(std::string_view slice) {
    for (const rc::StaticStringMapEntry<rc::TopLevelKeywords> &entry : rc::TopLevelKeywords_map) {
        if (utils::asciiEqlIgnoreCase(slice, entry.key)) return entry.value;
    }
    return std::nullopt;
}

/// Reproduces std.StaticStringMapWithEql(rc.rc::AcceleratorTypeAndOptions, eqlAsciiIgnoreCase).has.
bool hasAcceleratorTypeOrOption(std::string_view slice) {
    for (const rc::StaticStringMapEntry<rc::AcceleratorTypeAndOptions> &entry : rc::AcceleratorTypeAndOptions_map) {
        if (utils::asciiEqlIgnoreCase(slice, entry.key)) return true;
    }
    return false;
}

errors::ErrorDetailsWithoutCodePage makeErrorDetails(
    errors::ErrorDetails::Error err, lex::Token token) {
    errors::ErrorDetailsWithoutCodePage details;
    details.err = err;
    details.token = token;
    return details;
}

errors::ErrorDetails makeErrorDetailsWithCodePage(
    errors::ErrorDetails::Error err, code_pages::SupportedCodePage code_page, lex::Token token) {
    errors::ErrorDetails details;
    details.err = err;
    details.code_page = code_page;
    details.token = token;
    return details;
}

Parser::ParseExpressionOptions::AllowedTypes allowedTypes(bool literal, bool number, bool string) {
    Parser::ParseExpressionOptions::AllowedTypes types;
    types.literal = literal;
    types.number = number;
    types.string = string;
    return types;
}

Parser::ParseExpressionOptions::NestingContext incrementNestingContext(
    Parser::ParseExpressionOptions::NestingContext ctx, lex::Token first_token,
    lex::Token most_recent_token) {
    Parser::ParseExpressionOptions::NestingContext result;
    result.first_token =
        ctx.first_token.has_value() ? ctx.first_token : std::optional<lex::Token>(first_token);
    result.last_token = most_recent_token;
    result.level = ctx.level + 1;
    return result;
}

Parser::Error addErrorDetailsWithCodePage(Parser *self, errors::ErrorDetails details);
Parser::Error addErrorDetailsWithCodePageAndFail(Parser *self, errors::ErrorDetails details);
Parser::Error addErrorDetails(
    Parser *self, errors::ErrorDetailsWithoutCodePage details_without_code_page);
Parser::Error addErrorDetailsAndFail(
    Parser *self, errors::ErrorDetailsWithoutCodePage details_without_code_page);
Parser::Error nextToken(Parser *self, lex::Lexer::LexMethod method);
Parser::Error lookaheadToken(Parser *self, lex::Lexer::LexMethod method, lex::Token &out);
std::string_view tokenSlice(Parser *self);
Parser::Error checkId(Parser *self);
Parser::Error check(Parser *self, lex::Token::Id expected_token_id);
Parser::Error checkResource(Parser *self, rc::ResourceType &out);
Parser::Error parseOptionalToken(Parser *self, lex::Token::Id id, bool &out);
Parser::Error parseOptionalTokenAdvanced(
    Parser *self, lex::Token::Id id, lex::Lexer::LexMethod method, bool &out);
Parser::Error skipAnyCommas(Parser *self);
Parser::Error parseExpression(
    Parser *self, Parser::ParseExpressionOptions options, ast::Node *&out);
Parser::Error parsePrimary(
    Parser *self, Parser::ParseExpressionOptions options, ast::Node *&out);
Parser::Error lookaheadCouldBeNumberExpression(Parser *self, NotAllowed not_allowed, bool &out);
Parser::Error parseStatements(Parser *self, std::vector<ast::Node *> &out);
Parser::Error parseStatement(Parser *self, ast::Node *&out);
Parser::Error parseCommonResourceAttributes(Parser *self, std::vector<lex::Token> &out);
Parser::Error parseOptionalStatements(
    Parser *self, rc::ResourceType resource, std::vector<ast::Node *> &out);
Parser::Error parseRawDataBlock(Parser *self, std::vector<ast::Node *> &out);
Parser::Error parseControlStatement(Parser *self, rc::ResourceType resource, ast::Node *&out);
Parser::Error parseToolbarButtonStatement(Parser *self, ast::Node *&out);
Parser::Error parseMenuItemStatement(
    Parser *self, rc::ResourceType resource, lex::Token top_level_menu_id_token, uint32_t nesting_level,
    ast::Node *&out);
Parser::Error parseVersionStatement(Parser *self, ast::Node *&out);
Parser::Error parseVersionBlockOrValue(
    Parser *self, lex::Token top_level_version_id_token, uint32_t nesting_level, ast::Node *&out);
Parser::Error parseBlockValuesList(
    Parser *self, bool had_comma_before_first_value, std::vector<ast::Node *> &out);
bool numberExpressionContainsAnyLSuffixes(
    ast::Node *expression_node, std::string_view source,
    const ast::CodePageLookup *code_page_lookup);
Parser::Error parseLanguageStatement(Parser *self, ast::Node *&out);
Parser::Error parseRoot(Parser *self, ast::Node *&out);

Parser::Error parseRoot(Parser *self, ast::Node *&out) {
    std::vector<ast::Node *> statements;
    Parser::Error err = parseStatements(self, statements);
    if (err != Parser::Error::Ok) return err;
    err = check(self, lex::Token::Id::eof);
    if (err != Parser::Error::Ok) return err;

    ast::Node::Root *node = new ast::Node::Root;
    node->body = std::move(statements);
    out = &node->base;
    return Parser::Error::Ok;
}

Parser::Error parseStatements(Parser *self, std::vector<ast::Node *> &statements) {
    while (true) {
        Parser::Error err = nextToken(self, lex::Lexer::LexMethod::whitespace_delimiter_only);
        if (err != Parser::Error::Ok) return err;
        if (self->state.token.id == lex::Token::Id::eof) break;
        ast::Node *statement = nullptr;
        err = parseStatement(self, statement);
        if (err != Parser::Error::Ok) return err;
        statements.push_back(statement);
    }
    return Parser::Error::Ok;
}

Parser::Error parseCommonResourceAttributes(Parser *self, std::vector<lex::Token> &out) {
    std::vector<lex::Token> common_resource_attributes;
    while (true) {
        lex::Token maybe_common_resource_attribute;
        Parser::Error err = lookaheadToken(
            self, lex::Lexer::LexMethod::normal, maybe_common_resource_attribute);
        if (err != Parser::Error::Ok) return err;
        if (maybe_common_resource_attribute.id == lex::Token::Id::literal &&
            hasCommonResourceAttribute(maybe_common_resource_attribute.slice(self->lexer->buffer))) {
            common_resource_attributes.push_back(maybe_common_resource_attribute);
            err = nextToken(self, lex::Lexer::LexMethod::normal);
            if (err != Parser::Error::Ok) return err;
        } else {
            break;
        }
    }
    out = std::move(common_resource_attributes);
    return Parser::Error::Ok;
}

Parser::Error parseOptionalStatements(
    Parser *self, rc::ResourceType resource, std::vector<ast::Node *> &out) {
    std::vector<ast::Node *> optional_statements;

    constexpr size_t num_statement_types = 9;
    std::array<bool, num_statement_types> statement_type_has_duplicates{};
    std::array<ast::Node *, num_statement_types> last_statement_per_type{};

    while (true) {
        lex::Token lookahead_token;
        Parser::Error err = lookaheadToken(self, lex::Lexer::LexMethod::normal, lookahead_token);
        if (err != Parser::Error::Ok) return err;
        if (lookahead_token.id != lex::Token::Id::literal) break;
        std::string_view slice = lookahead_token.slice(self->lexer->buffer);
        std::optional<rc::OptionalStatements> optional_statement_type = lookupOptionalStatement(slice);
        if (!optional_statement_type.has_value()) {
            if (resource == rc::ResourceType::dialog || resource == rc::ResourceType::dialogex) {
                optional_statement_type = lookupOptionalStatementDialog(slice);
            }
            if (!optional_statement_type.has_value()) break;
        }
        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;

        const size_t type_i = static_cast<size_t>(*optional_statement_type);
        if (last_statement_per_type[type_i] != nullptr) {
            statement_type_has_duplicates[type_i] = true;
        }

        switch (*optional_statement_type) {
        case rc::OptionalStatements::language: {
            ast::Node *language = nullptr;
            err = parseLanguageStatement(self, language);
            if (err != Parser::Error::Ok) return err;
            optional_statements.push_back(language);
            break;
        }
        case rc::OptionalStatements::version:
        case rc::OptionalStatements::characteristics:
        case rc::OptionalStatements::style:
        case rc::OptionalStatements::exstyle: {
            lex::Token identifier = self->state.token;
            Parser::ParseExpressionOptions options;
            options.can_contain_not_expressions =
                *optional_statement_type == rc::OptionalStatements::style ||
                *optional_statement_type == rc::OptionalStatements::exstyle;
            options.allowed_types = allowedTypes(false, true, false);
            ast::Node *value = nullptr;
            err = parseExpression(self, options, value);
            if (err != Parser::Error::Ok) return err;
            ast::Node::SimpleStatement *node = new ast::Node::SimpleStatement;
            node->identifier = identifier;
            node->value = value;
            optional_statements.push_back(&node->base);
            break;
        }
        case rc::OptionalStatements::caption: {
            lex::Token identifier = self->state.token;
            err = nextToken(self, lex::Lexer::LexMethod::normal);
            if (err != Parser::Error::Ok) return err;
            lex::Token value = self->state.token;
            if (!value.isStringLiteral()) {
                errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                    errors::ErrorDetails::Error::expected_something_else, value);
                errors::ErrorDetails::ExpectedTypes types;
                types.string_literal = true;
                details.extra.expected_types = types;
                return addErrorDetailsAndFail(self, details);
            }
            ast::Node::Literal *value_node = new ast::Node::Literal;
            value_node->token = value;
            ast::Node::SimpleStatement *node = new ast::Node::SimpleStatement;
            node->identifier = identifier;
            node->value = &value_node->base;
            optional_statements.push_back(&node->base);
            break;
        }
        case rc::OptionalStatements::class_: {
            lex::Token identifier = self->state.token;
            Parser::ParseExpressionOptions options;
            options.allowed_types = allowedTypes(false, true, true);
            ast::Node *value = nullptr;
            err = parseExpression(self, options, value);
            if (err != Parser::Error::Ok) return err;
            ast::Node::SimpleStatement *node = new ast::Node::SimpleStatement;
            node->identifier = identifier;
            node->value = value;
            optional_statements.push_back(&node->base);
            break;
        }
        case rc::OptionalStatements::menu: {
            lex::Token identifier = self->state.token;
            err = nextToken(self, lex::Lexer::LexMethod::whitespace_delimiter_only);
            if (err != Parser::Error::Ok) return err;
            err = check(self, lex::Token::Id::literal);
            if (err != Parser::Error::Ok) return err;
            ast::Node::Literal *value_node = new ast::Node::Literal;
            value_node->token = self->state.token;
            ast::Node::SimpleStatement *node = new ast::Node::SimpleStatement;
            node->identifier = identifier;
            node->value = &value_node->base;
            optional_statements.push_back(&node->base);
            break;
        }
        case rc::OptionalStatements::font: {
            lex::Token identifier = self->state.token;
            Parser::ParseExpressionOptions point_size_options;
            point_size_options.allowed_types = allowedTypes(false, true, false);
            ast::Node *point_size = nullptr;
            err = parseExpression(self, point_size_options, point_size);
            if (err != Parser::Error::Ok) return err;

            err = skipAnyCommas(self);
            if (err != Parser::Error::Ok) return err;

            err = nextToken(self, lex::Lexer::LexMethod::normal);
            if (err != Parser::Error::Ok) return err;
            lex::Token typeface = self->state.token;
            if (!typeface.isStringLiteral()) {
                errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                    errors::ErrorDetails::Error::expected_something_else, typeface);
                errors::ErrorDetails::ExpectedTypes types;
                types.string_literal = true;
                details.extra.expected_types = types;
                return addErrorDetailsAndFail(self, details);
            }

            ast::Node *weight = nullptr;
            ast::Node *italic = nullptr;
            ast::Node *char_set = nullptr;
            {
                Parser::OptionalParamParser optional_param_parser;
                optional_param_parser.finished = false;
                optional_param_parser.parser = self;
                switch (resource) {
                case rc::ResourceType::dialogex: {
                    do {
                        weight = nullptr;
                        err = optional_param_parser.parse(
                            Parser::OptionalParamParser::Options{}, weight);
                        if (err != Parser::Error::Ok) return err;
                        if (optional_param_parser.finished) break;
                        bool has_comma = false;
                        err = parseOptionalToken(self, lex::Token::Id::comma, has_comma);
                        if (err != Parser::Error::Ok) return err;
                        if (!has_comma) break;
                        Parser::ParseExpressionOptions italic_options;
                        italic_options.allowed_types = allowedTypes(false, true, false);
                        italic = nullptr;
                        err = parseExpression(self, italic_options, italic);
                        if (err != Parser::Error::Ok) return err;
                        char_set = nullptr;
                        err = optional_param_parser.parse(
                            Parser::OptionalParamParser::Options{}, char_set);
                        if (err != Parser::Error::Ok) return err;
                        if (optional_param_parser.finished) break;
                    } while (false);
                    break;
                }
                case rc::ResourceType::dialog:
                    break;
                default:
                    assert(false);
                    break;
                }
            }

            ast::Node::FontStatement *node = new ast::Node::FontStatement;
            node->identifier = identifier;
            node->point_size = point_size;
            node->typeface = typeface;
            node->weight = weight;
            node->italic = italic;
            node->char_set = char_set;
            optional_statements.push_back(&node->base);
            break;
        }
        }

        last_statement_per_type[type_i] = optional_statements[optional_statements.size() - 1];
    }

    for (ast::Node *optional_statement : optional_statements) {
        size_t type_i = 0;
        switch (optional_statement->id) {
        case ast::Node::Id::simple_statement: {
            ast::Node::SimpleStatement *simple_statement =
                reinterpret_cast<ast::Node::SimpleStatement *>(optional_statement);
            lex::Token statement_identifier = simple_statement->identifier;
            std::string_view slice = statement_identifier.slice(self->lexer->buffer);
            std::optional<rc::OptionalStatements> optional_statement_type =
                lookupOptionalStatement(slice);
            if (!optional_statement_type.has_value()) {
                optional_statement_type = lookupOptionalStatementDialog(slice);
            }
            assert(optional_statement_type.has_value());
            type_i = static_cast<size_t>(*optional_statement_type);
            break;
        }
        case ast::Node::Id::font_statement:
            type_i = static_cast<size_t>(rc::OptionalStatements::font);
            break;
        case ast::Node::Id::language_statement:
            type_i = static_cast<size_t>(rc::OptionalStatements::language);
            break;
        default:
            assert(false);
            break;
        }
        if (!statement_type_has_duplicates[type_i]) continue;
        if (optional_statement == last_statement_per_type[type_i]) continue;

        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::duplicate_optional_statement_skipped,
            optional_statement->getFirstToken());
        details.type = errors::ErrorDetails::Type::warning;
        details.token_span_start = optional_statement->getFirstToken();
        details.token_span_end = optional_statement->getLastToken();
        Parser::Error err = addErrorDetails(self, details);
        if (err != Parser::Error::Ok) return err;
    }

    out = std::move(optional_statements);
    return Parser::Error::Ok;
}

Parser::Error parseStatement(Parser *self, ast::Node *&out) {
    lex::Token first_token = self->state.token;
    assert(first_token.id == lex::Token::Id::literal);

    std::optional<rc::TopLevelKeywords> maybe_keyword =
        lookupTopLevelKeyword(first_token.slice(self->lexer->buffer));
    if (maybe_keyword.has_value()) {
        switch (*maybe_keyword) {
        case rc::TopLevelKeywords::language: {
            ast::Node *language_statement = nullptr;
            Parser::Error err = parseLanguageStatement(self, language_statement);
            if (err != Parser::Error::Ok) return err;
            out = language_statement;
            return Parser::Error::Ok;
        }
        case rc::TopLevelKeywords::version:
        case rc::TopLevelKeywords::characteristics: {
            lex::Token identifier = self->state.token;
            Parser::ParseExpressionOptions options;
            options.allowed_types = allowedTypes(false, true, false);
            ast::Node *value = nullptr;
            Parser::Error err = parseExpression(self, options, value);
            if (err != Parser::Error::Ok) return err;
            ast::Node::SimpleStatement *node = new ast::Node::SimpleStatement;
            node->identifier = identifier;
            node->value = value;
            out = &node->base;
            return Parser::Error::Ok;
        }
        case rc::TopLevelKeywords::stringtable: {
            std::vector<lex::Token> common_resource_attributes;
            Parser::Error err = parseCommonResourceAttributes(self, common_resource_attributes);
            if (err != Parser::Error::Ok) return err;
            std::vector<ast::Node *> optional_statements;
            err = parseOptionalStatements(self, rc::ResourceType::stringtable, optional_statements);
            if (err != Parser::Error::Ok) return err;

            err = nextToken(self, lex::Lexer::LexMethod::normal);
            if (err != Parser::Error::Ok) return err;
            lex::Token begin_token = self->state.token;
            err = check(self, lex::Token::Id::begin);
            if (err != Parser::Error::Ok) return err;

            std::vector<ast::Node *> strings;
            while (true) {
                lex::Token maybe_end_token;
                err = lookaheadToken(self, lex::Lexer::LexMethod::normal, maybe_end_token);
                if (err != Parser::Error::Ok) return err;
                switch (maybe_end_token.id) {
                case lex::Token::Id::end:
                    err = nextToken(self, lex::Lexer::LexMethod::normal);
                    if (err != Parser::Error::Ok) return err;
                    break;
                case lex::Token::Id::eof: {
                    errors::ErrorDetails details = makeErrorDetailsWithCodePage(
                        errors::ErrorDetails::Error::unfinished_string_table_block,
                        self->lexer->current_code_page, maybe_end_token);
                    return addErrorDetailsWithCodePageAndFail(self, details);
                }
                default:
                    break;
                }
                if (maybe_end_token.id == lex::Token::Id::end) break;

                Parser::ParseExpressionOptions id_options;
                id_options.allowed_types = allowedTypes(false, true, false);
                ast::Node *id_expression = nullptr;
                err = parseExpression(self, id_options, id_expression);
                if (err != Parser::Error::Ok) return err;

                bool has_comma = false;
                err = parseOptionalToken(self, lex::Token::Id::comma, has_comma);
                if (err != Parser::Error::Ok) return err;
                std::optional<lex::Token> comma_token = std::nullopt;
                if (has_comma) comma_token = self->state.token;

                err = nextToken(self, lex::Lexer::LexMethod::normal);
                if (err != Parser::Error::Ok) return err;
                if (self->state.token.id != lex::Token::Id::quoted_ascii_string &&
                    self->state.token.id != lex::Token::Id::quoted_wide_string) {
                    errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                        errors::ErrorDetails::Error::expected_something_else, self->state.token);
                    errors::ErrorDetails::ExpectedTypes types;
                    types.string_literal = true;
                    details.extra.expected_types = types;
                    return addErrorDetailsAndFail(self, details);
                }

                ast::Node::StringTableString *string_node = new ast::Node::StringTableString;
                string_node->id = id_expression;
                string_node->maybe_comma = comma_token;
                string_node->string = self->state.token;
                strings.push_back(&string_node->base);
            }

            if (strings.empty()) {
                errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                    errors::ErrorDetails::Error::expected_token, self->state.token);
                details.extra.expected = lex::Token::Id::number;
                return addErrorDetailsAndFail(self, details);
            }

            lex::Token end_token = self->state.token;
            err = check(self, lex::Token::Id::end);
            if (err != Parser::Error::Ok) return err;

            ast::Node::StringTable *node = new ast::Node::StringTable;
            node->type = first_token;
            node->common_resource_attributes = std::move(common_resource_attributes);
            node->optional_statements = std::move(optional_statements);
            node->begin_token = begin_token;
            node->strings = std::move(strings);
            node->end_token = end_token;
            out = &node->base;
            return Parser::Error::Ok;
        }
        }
    }

    lex::Token maybe_eof;
    Parser::Error err =
        lookaheadToken(self, lex::Lexer::LexMethod::whitespace_delimiter_only, maybe_eof);
    if (err != Parser::Error::Ok) return err;
    if (maybe_eof.id == lex::Token::Id::eof) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::dangling_literal_at_eof, first_token);
        details.type = errors::ErrorDetails::Type::warning;
        err = addErrorDetails(self, details);
        if (err != Parser::Error::Ok) return err;

        std::vector<lex::Token> context = {first_token, maybe_eof};
        ast::Node::Invalid *invalid_node = new ast::Node::Invalid;
        invalid_node->context = std::move(context);
        out = &invalid_node->base;
        return Parser::Error::Ok;
    }

    lex::Token id_token = first_token;
    code_pages::SupportedCodePage id_code_page = self->lexer->current_code_page;
    err = nextToken(self, lex::Lexer::LexMethod::whitespace_delimiter_only);
    if (err != Parser::Error::Ok) return err;
    rc::ResourceType resource = rc::ResourceType::user_defined;
    err = checkResource(self, resource);
    if (err != Parser::Error::Ok) return err;
    lex::Token type_token = self->state.token;

    if (resource == rc::ResourceType::string_num) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::string_resource_as_numeric_type, type_token);
        err = addErrorDetails(self, details);
        if (err != Parser::Error::Ok) return err;
        errors::ErrorDetailsWithoutCodePage note = makeErrorDetails(
            errors::ErrorDetails::Error::string_resource_as_numeric_type, type_token);
        note.type = errors::ErrorDetails::Type::note;
        note.print_source_line = false;
        return addErrorDetailsAndFail(self, note);
    }

    if (resource == rc::ResourceType::font) {
        literals::SourceBytes id_bytes{
            id_token.slice(self->lexer->buffer), id_code_page};
        res::NameOrOrdinal maybe_ordinal;
        if (!res::NameOrOrdinal::maybeOrdinalFromString(id_bytes, maybe_ordinal)) {
            res::NameOrOrdinal would_be_win32_rc_ordinal;
            if (res::NameOrOrdinal::maybeNonAsciiOrdinalFromString(
                    id_bytes, would_be_win32_rc_ordinal)) {
                errors::ErrorDetailsWithoutCodePage id_details = makeErrorDetails(
                    errors::ErrorDetails::Error::id_must_be_ordinal, id_token);
                id_details.extra.resource = resource;
                err = addErrorDetails(self, id_details);
                if (err != Parser::Error::Ok) return err;
                errors::ErrorDetailsWithoutCodePage note = makeErrorDetails(
                    errors::ErrorDetails::Error::win32_non_ascii_ordinal, id_token);
                note.type = errors::ErrorDetails::Type::note;
                note.print_source_line = false;
                note.extra.number = would_be_win32_rc_ordinal.ordinal;
                return addErrorDetailsAndFail(self, note);
            } else {
                errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                    errors::ErrorDetails::Error::id_must_be_ordinal, id_token);
                details.extra.resource = resource;
                return addErrorDetailsAndFail(self, details);
            }
        }
    }

    if (resource == rc::ResourceType::accelerators) {
        std::vector<lex::Token> common_resource_attributes;
        err = parseCommonResourceAttributes(self, common_resource_attributes);
        if (err != Parser::Error::Ok) return err;
        std::vector<ast::Node *> optional_statements;
        err = parseOptionalStatements(self, resource, optional_statements);
        if (err != Parser::Error::Ok) return err;

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token begin_token = self->state.token;
        err = check(self, lex::Token::Id::begin);
        if (err != Parser::Error::Ok) return err;

        std::vector<ast::Node *> accelerators;
        while (true) {
            lex::Token lookahead;
            err = lookaheadToken(self, lex::Lexer::LexMethod::normal, lookahead);
            if (err != Parser::Error::Ok) return err;
            if (lookahead.id == lex::Token::Id::end || lookahead.id == lex::Token::Id::eof) {
                err = nextToken(self, lex::Lexer::LexMethod::normal);
                if (err != Parser::Error::Ok) return err;
                break;
            }
            Parser::ParseExpressionOptions event_options;
            event_options.allowed_types = allowedTypes(false, true, true);
            ast::Node *event = nullptr;
            err = parseExpression(self, event_options, event);
            if (err != Parser::Error::Ok) return err;

            err = nextToken(self, lex::Lexer::LexMethod::normal);
            if (err != Parser::Error::Ok) return err;
            err = check(self, lex::Token::Id::comma);
            if (err != Parser::Error::Ok) return err;

            Parser::ParseExpressionOptions idvalue_options;
            idvalue_options.allowed_types = allowedTypes(false, true, false);
            ast::Node *idvalue = nullptr;
            err = parseExpression(self, idvalue_options, idvalue);
            if (err != Parser::Error::Ok) return err;

            std::vector<lex::Token> type_and_options;
            while (true) {
                bool has_comma = false;
                err = parseOptionalToken(self, lex::Token::Id::comma, has_comma);
                if (err != Parser::Error::Ok) return err;
                if (!has_comma) break;

                err = nextToken(self, lex::Lexer::LexMethod::normal);
                if (err != Parser::Error::Ok) return err;
                if (!hasAcceleratorTypeOrOption(tokenSlice(self))) {
                    errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                        errors::ErrorDetails::Error::expected_something_else, self->state.token);
                    errors::ErrorDetails::ExpectedTypes types;
                    types.accelerator_type_or_option = true;
                    details.extra.expected_types = types;
                    return addErrorDetailsAndFail(self, details);
                }
                type_and_options.push_back(self->state.token);
            }

            ast::Node::Accelerator *node = new ast::Node::Accelerator;
            node->event = event;
            node->idvalue = idvalue;
            node->type_and_options = std::move(type_and_options);
            accelerators.push_back(&node->base);
        }

        lex::Token end_token = self->state.token;
        err = check(self, lex::Token::Id::end);
        if (err != Parser::Error::Ok) return err;

        ast::Node::Accelerators *node = new ast::Node::Accelerators;
        node->id = id_token;
        node->type = type_token;
        node->common_resource_attributes = std::move(common_resource_attributes);
        node->optional_statements = std::move(optional_statements);
        node->begin_token = begin_token;
        node->accelerators = std::move(accelerators);
        node->end_token = end_token;
        out = &node->base;
        return Parser::Error::Ok;
    }

    if (resource == rc::ResourceType::dialog || resource == rc::ResourceType::dialogex) {
        std::vector<lex::Token> common_resource_attributes;
        err = parseCommonResourceAttributes(self, common_resource_attributes);
        if (err != Parser::Error::Ok) return err;

        Parser::ParseExpressionOptions number_options;
        number_options.allowed_types = allowedTypes(false, true, false);
        ast::Node *x = nullptr;
        err = parseExpression(self, number_options, x);
        if (err != Parser::Error::Ok) return err;
        bool ignored_comma = false;
        err = parseOptionalToken(self, lex::Token::Id::comma, ignored_comma);
        if (err != Parser::Error::Ok) return err;

        ast::Node *y = nullptr;
        err = parseExpression(self, number_options, y);
        if (err != Parser::Error::Ok) return err;
        err = parseOptionalToken(self, lex::Token::Id::comma, ignored_comma);
        if (err != Parser::Error::Ok) return err;

        ast::Node *width = nullptr;
        err = parseExpression(self, number_options, width);
        if (err != Parser::Error::Ok) return err;
        err = parseOptionalToken(self, lex::Token::Id::comma, ignored_comma);
        if (err != Parser::Error::Ok) return err;

        ast::Node *height = nullptr;
        err = parseExpression(self, number_options, height);
        if (err != Parser::Error::Ok) return err;

        Parser::OptionalParamParser optional_param_parser;
        optional_param_parser.finished = false;
        optional_param_parser.parser = self;
        ast::Node *help_id = nullptr;
        err = optional_param_parser.parse(Parser::OptionalParamParser::Options{}, help_id);
        if (err != Parser::Error::Ok) return err;

        std::vector<ast::Node *> optional_statements;
        err = parseOptionalStatements(self, resource, optional_statements);
        if (err != Parser::Error::Ok) return err;

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token begin_token = self->state.token;
        err = check(self, lex::Token::Id::begin);
        if (err != Parser::Error::Ok) return err;

        std::vector<ast::Node *> controls;
        while (true) {
            ast::Node *control_node = nullptr;
            err = parseControlStatement(self, resource, control_node);
            if (err != Parser::Error::Ok) return err;
            if (control_node == nullptr) break;
            if (controls.size() >= static_cast<size_t>(std::numeric_limits<uint16_t>::max())) {
                errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                    errors::ErrorDetails::Error::too_many_dialog_controls_or_toolbar_buttons,
                    id_token);
                details.extra.resource = resource;
                err = addErrorDetails(self, details);
                if (err != Parser::Error::Ok) return err;
                errors::ErrorDetailsWithoutCodePage note = makeErrorDetails(
                    errors::ErrorDetails::Error::too_many_dialog_controls_or_toolbar_buttons,
                    control_node->getFirstToken());
                note.type = errors::ErrorDetails::Type::note;
                note.token_span_end = control_node->getLastToken();
                note.extra.resource = resource;
                return addErrorDetailsAndFail(self, note);
            }
            controls.push_back(control_node);
        }

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token end_token = self->state.token;
        err = check(self, lex::Token::Id::end);
        if (err != Parser::Error::Ok) return err;

        ast::Node::Dialog *node = new ast::Node::Dialog;
        node->id = id_token;
        node->type = type_token;
        node->common_resource_attributes = std::move(common_resource_attributes);
        node->x = x;
        node->y = y;
        node->width = width;
        node->height = height;
        node->help_id = help_id;
        node->optional_statements = std::move(optional_statements);
        node->begin_token = begin_token;
        node->controls = std::move(controls);
        node->end_token = end_token;
        out = &node->base;
        return Parser::Error::Ok;
    }

    if (resource == rc::ResourceType::toolbar) {
        std::vector<lex::Token> common_resource_attributes;
        err = parseCommonResourceAttributes(self, common_resource_attributes);
        if (err != Parser::Error::Ok) return err;

        Parser::ParseExpressionOptions number_options;
        number_options.allowed_types = allowedTypes(false, true, false);
        ast::Node *button_width = nullptr;
        err = parseExpression(self, number_options, button_width);
        if (err != Parser::Error::Ok) return err;

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        err = check(self, lex::Token::Id::comma);
        if (err != Parser::Error::Ok) return err;

        ast::Node *button_height = nullptr;
        err = parseExpression(self, number_options, button_height);
        if (err != Parser::Error::Ok) return err;

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token begin_token = self->state.token;
        err = check(self, lex::Token::Id::begin);
        if (err != Parser::Error::Ok) return err;

        std::vector<ast::Node *> buttons;
        while (true) {
            ast::Node *button_node = nullptr;
            err = parseToolbarButtonStatement(self, button_node);
            if (err != Parser::Error::Ok) return err;
            if (button_node == nullptr) break;
            if (buttons.size() >= static_cast<size_t>(std::numeric_limits<uint16_t>::max())) {
                errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                    errors::ErrorDetails::Error::too_many_dialog_controls_or_toolbar_buttons,
                    id_token);
                details.extra.resource = resource;
                err = addErrorDetails(self, details);
                if (err != Parser::Error::Ok) return err;
                errors::ErrorDetailsWithoutCodePage note = makeErrorDetails(
                    errors::ErrorDetails::Error::too_many_dialog_controls_or_toolbar_buttons,
                    button_node->getFirstToken());
                note.type = errors::ErrorDetails::Type::note;
                note.token_span_end = button_node->getLastToken();
                note.extra.resource = resource;
                return addErrorDetailsAndFail(self, note);
            }
            buttons.push_back(button_node);
        }

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token end_token = self->state.token;
        err = check(self, lex::Token::Id::end);
        if (err != Parser::Error::Ok) return err;

        ast::Node::Toolbar *node = new ast::Node::Toolbar;
        node->id = id_token;
        node->type = type_token;
        node->common_resource_attributes = std::move(common_resource_attributes);
        node->button_width = button_width;
        node->button_height = button_height;
        node->begin_token = begin_token;
        node->buttons = std::move(buttons);
        node->end_token = end_token;
        out = &node->base;
        return Parser::Error::Ok;
    }

    if (resource == rc::ResourceType::menu || resource == rc::ResourceType::menuex) {
        std::vector<lex::Token> common_resource_attributes;
        err = parseCommonResourceAttributes(self, common_resource_attributes);
        if (err != Parser::Error::Ok) return err;

        ast::Node *help_id = nullptr;
        if (resource == rc::ResourceType::menuex) {
            bool could_be_number = false;
            err = lookaheadCouldBeNumberExpression(
                self, NotAllowed::not_disallowed, could_be_number);
            if (err != Parser::Error::Ok) return err;
            if (could_be_number) {
                Parser::ParseExpressionOptions help_options;
                help_options.is_known_to_be_number_expression = true;
                err = parseExpression(self, help_options, help_id);
                if (err != Parser::Error::Ok) return err;
            }
        }
        std::vector<ast::Node *> optional_statements;
        err = parseOptionalStatements(self, rc::ResourceType::stringtable, optional_statements);
        if (err != Parser::Error::Ok) return err;

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token begin_token = self->state.token;
        err = check(self, lex::Token::Id::begin);
        if (err != Parser::Error::Ok) return err;

        std::vector<ast::Node *> items;
        while (true) {
            ast::Node *item_node = nullptr;
            err = parseMenuItemStatement(self, resource, id_token, 1, item_node);
            if (err != Parser::Error::Ok) return err;
            if (item_node == nullptr) break;
            items.push_back(item_node);
        }

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token end_token = self->state.token;
        err = check(self, lex::Token::Id::end);
        if (err != Parser::Error::Ok) return err;

        if (items.empty()) {
            errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                errors::ErrorDetails::Error::empty_menu_not_allowed, type_token);
            return addErrorDetailsAndFail(self, details);
        }

        ast::Node::Menu *node = new ast::Node::Menu;
        node->id = id_token;
        node->type = type_token;
        node->common_resource_attributes = std::move(common_resource_attributes);
        node->optional_statements = std::move(optional_statements);
        node->help_id = help_id;
        node->begin_token = begin_token;
        node->items = std::move(items);
        node->end_token = end_token;
        out = &node->base;
        return Parser::Error::Ok;
    }

    if (resource == rc::ResourceType::versioninfo) {
        std::vector<lex::Token> common_resource_attributes;
        err = parseCommonResourceAttributes(self, common_resource_attributes);
        if (err != Parser::Error::Ok) return err;

        std::vector<ast::Node *> fixed_info;
        while (true) {
            ast::Node *version_statement = nullptr;
            err = parseVersionStatement(self, version_statement);
            if (err != Parser::Error::Ok) return err;
            if (version_statement == nullptr) break;
            fixed_info.push_back(version_statement);
        }

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token begin_token = self->state.token;
        err = check(self, lex::Token::Id::begin);
        if (err != Parser::Error::Ok) return err;

        std::vector<ast::Node *> block_statements;
        while (true) {
            ast::Node *block_node = nullptr;
            err = parseVersionBlockOrValue(self, id_token, 1, block_node);
            if (err != Parser::Error::Ok) return err;
            if (block_node == nullptr) break;
            block_statements.push_back(block_node);
        }

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token end_token = self->state.token;
        err = check(self, lex::Token::Id::end);
        if (err != Parser::Error::Ok) return err;

        ast::Node::VersionInfo *node = new ast::Node::VersionInfo;
        node->id = id_token;
        node->versioninfo = type_token;
        node->common_resource_attributes = std::move(common_resource_attributes);
        node->fixed_info = std::move(fixed_info);
        node->begin_token = begin_token;
        node->block_statements = std::move(block_statements);
        node->end_token = end_token;
        out = &node->base;
        return Parser::Error::Ok;
    }

    if (resource == rc::ResourceType::dlginclude) {
        std::vector<lex::Token> common_resource_attributes;
        err = parseCommonResourceAttributes(self, common_resource_attributes);
        if (err != Parser::Error::Ok) return err;

        Parser::ParseExpressionOptions filename_options;
        filename_options.allowed_types = allowedTypes(false, false, true);
        ast::Node *filename_expression = nullptr;
        err = parseExpression(self, filename_options, filename_expression);
        if (err != Parser::Error::Ok) return err;

        ast::Node::ResourceExternal *node = new ast::Node::ResourceExternal;
        node->id = id_token;
        node->type = type_token;
        node->common_resource_attributes = std::move(common_resource_attributes);
        node->filename = filename_expression;
        out = &node->base;
        return Parser::Error::Ok;
    }

    if (resource == rc::ResourceType::stringtable) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::name_or_id_not_allowed, id_token);
        details.extra.resource = resource;
        return addErrorDetailsAndFail(self, details);
    }

    std::vector<lex::Token> common_resource_attributes;
    err = parseCommonResourceAttributes(self, common_resource_attributes);
    if (err != Parser::Error::Ok) return err;

    lex::Token maybe_begin;
    err = lookaheadToken(self, lex::Lexer::LexMethod::normal, maybe_begin);
    if (err != Parser::Error::Ok) return err;
    if (maybe_begin.id == lex::Token::Id::begin) {
        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;

        if (!rc::canUseRawData(resource)) {
            errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                errors::ErrorDetails::Error::resource_type_cant_use_raw_data, self->state.token);
            details.extra.resource = resource;
            err = addErrorDetails(self, details);
            if (err != Parser::Error::Ok) return err;
            errors::ErrorDetailsWithoutCodePage note = makeErrorDetails(
                errors::ErrorDetails::Error::resource_type_cant_use_raw_data, self->state.token);
            note.type = errors::ErrorDetails::Type::note;
            note.print_source_line = false;
            return addErrorDetailsAndFail(self, note);
        }

        std::vector<ast::Node *> raw_data;
        err = parseRawDataBlock(self, raw_data);
        if (err != Parser::Error::Ok) return err;
        lex::Token end_token = self->state.token;

        ast::Node::ResourceRawData *node = new ast::Node::ResourceRawData;
        node->id = id_token;
        node->type = type_token;
        node->common_resource_attributes = std::move(common_resource_attributes);
        node->begin_token = maybe_begin;
        node->raw_data = std::move(raw_data);
        node->end_token = end_token;
        out = &node->base;
        return Parser::Error::Ok;
    }

    Parser::ParseExpressionOptions filename_options;
    errors::ErrorDetails::ExpectedTypes expected;
    expected.literal = true;
    expected.string_literal = true;
    filename_options.expected_types_override = expected;
    ast::Node *filename_expression = nullptr;
    err = parseExpression(self, filename_options, filename_expression);
    if (err != Parser::Error::Ok) return err;

    ast::Node::ResourceExternal *node = new ast::Node::ResourceExternal;
    node->id = id_token;
    node->type = type_token;
    node->common_resource_attributes = std::move(common_resource_attributes);
    node->filename = filename_expression;
    out = &node->base;
    return Parser::Error::Ok;
}

Parser::Error parseRawDataBlock(Parser *self, std::vector<ast::Node *> &out) {
    std::vector<ast::Node *> raw_data;
    while (true) {
        lex::Token maybe_end_token;
        Parser::Error err =
            lookaheadToken(self, lex::Lexer::LexMethod::normal, maybe_end_token);
        if (err != Parser::Error::Ok) return err;
        switch (maybe_end_token.id) {
        case lex::Token::Id::comma: {
            err = nextToken(self, lex::Lexer::LexMethod::normal);
            if (err != Parser::Error::Ok) return err;
            if (raw_data.empty()) {
                errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                    errors::ErrorDetails::Error::expected_something_else, self->state.token);
                errors::ErrorDetails::ExpectedTypes types;
                types.number = true;
                types.number_expression = true;
                types.string_literal = true;
                details.extra.expected_types = types;
                return addErrorDetailsAndFail(self, details);
            }
            continue;
        }
        case lex::Token::Id::end:
            err = nextToken(self, lex::Lexer::LexMethod::normal);
            if (err != Parser::Error::Ok) return err;
            break;
        case lex::Token::Id::eof: {
            errors::ErrorDetails details = makeErrorDetailsWithCodePage(
                errors::ErrorDetails::Error::unfinished_raw_data_block,
                self->lexer->current_code_page, maybe_end_token);
            return addErrorDetailsWithCodePageAndFail(self, details);
        }
        default:
            break;
        }
        if (maybe_end_token.id == lex::Token::Id::end) break;

        Parser::ParseExpressionOptions options;
        options.allowed_types = allowedTypes(false, true, true);
        ast::Node *expression = nullptr;
        err = parseExpression(self, options, expression);
        if (err != Parser::Error::Ok) return err;
        raw_data.push_back(expression);

        if (expression->isNumberExpression()) {
            lex::Token maybe_close_paren;
            err = lookaheadToken(self, lex::Lexer::LexMethod::normal, maybe_close_paren);
            if (err != Parser::Error::Ok) return err;
            if (maybe_close_paren.id == lex::Token::Id::close_paren) {
                err = nextToken(self, lex::Lexer::LexMethod::normal);
                if (err != Parser::Error::Ok) return err;
                errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                    errors::ErrorDetails::Error::expected_token, self->state.token);
                details.extra.expected = lex::Token::Id::operator_;
                return addErrorDetailsAndFail(self, details);
            }
        }
    }
    out = std::move(raw_data);
    return Parser::Error::Ok;
}

Parser::Error parseControlStatement(Parser *self, rc::ResourceType resource, ast::Node *&out) {
    lex::Token control_token;
    Parser::Error err = lookaheadToken(self, lex::Lexer::LexMethod::normal, control_token);
    if (err != Parser::Error::Ok) return err;
    std::optional<rc::Control> maybe_control = lookupControl(control_token.slice(self->lexer->buffer));
    if (!maybe_control.has_value()) {
        out = nullptr;
        return Parser::Error::Ok;
    }
    rc::Control control = *maybe_control;
    err = nextToken(self, lex::Lexer::LexMethod::normal);
    if (err != Parser::Error::Ok) return err;

    err = skipAnyCommas(self);
    if (err != Parser::Error::Ok) return err;

    std::optional<lex::Token> text = std::nullopt;
    if (rc::hasTextParam(control)) {
        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        switch (self->state.token.id) {
        case lex::Token::Id::quoted_ascii_string:
        case lex::Token::Id::quoted_wide_string:
        case lex::Token::Id::number:
            text = self->state.token;
            break;
        default: {
            errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                errors::ErrorDetails::Error::expected_something_else, self->state.token);
            errors::ErrorDetails::ExpectedTypes types;
            types.number = true;
            types.string_literal = true;
            details.extra.expected_types = types;
            return addErrorDetailsAndFail(self, details);
        }
        }
        err = skipAnyCommas(self);
        if (err != Parser::Error::Ok) return err;
    }

    Parser::ParseExpressionOptions number_options;
    number_options.allowed_types = allowedTypes(false, true, false);
    ast::Node *id = nullptr;
    err = parseExpression(self, number_options, id);
    if (err != Parser::Error::Ok) return err;

    err = skipAnyCommas(self);
    if (err != Parser::Error::Ok) return err;

    ast::Node *class_node = nullptr;
    ast::Node *style = nullptr;
    if (control == rc::Control::control) {
        Parser::ParseExpressionOptions class_options;
        err = parseExpression(self, class_options, class_node);
        if (err != Parser::Error::Ok) return err;
        if (class_node->id == ast::Node::Id::literal) {
            ast::Node::Literal *class_literal = class_node->cast<ast::Node::Id::literal>();
            const bool is_invalid_control_class =
                class_literal->token.id == lex::Token::Id::literal &&
                !hasControlClass(class_literal->token.slice(self->lexer->buffer));
            if (is_invalid_control_class) {
                errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                    errors::ErrorDetails::Error::expected_something_else, self->state.token);
                errors::ErrorDetails::ExpectedTypes types;
                types.control_class = true;
                details.extra.expected_types = types;
                return addErrorDetailsAndFail(self, details);
            }
        }
        err = skipAnyCommas(self);
        if (err != Parser::Error::Ok) return err;
        Parser::ParseExpressionOptions style_options;
        style_options.can_contain_not_expressions = true;
        style_options.allowed_types = allowedTypes(false, true, false);
        err = parseExpression(self, style_options, style);
        if (err != Parser::Error::Ok) return err;

        lex::Token lookahead_token;
        err = lookaheadToken(self, lex::Lexer::LexMethod::normal, lookahead_token);
        if (err != Parser::Error::Ok) return err;
        if (lookahead_token.id != lex::Token::Id::comma &&
            lookahead_token.id != lex::Token::Id::eof) {
            errors::ErrorDetails details = makeErrorDetailsWithCodePage(
                errors::ErrorDetails::Error::rc_could_miscompile_control_params,
                self->lexer->current_code_page, lookahead_token);
            details.type = errors::ErrorDetails::Type::warning;
            err = addErrorDetailsWithCodePage(self, details);
            if (err != Parser::Error::Ok) return err;
            errors::ErrorDetails note = makeErrorDetailsWithCodePage(
                errors::ErrorDetails::Error::rc_could_miscompile_control_params,
                self->lexer->current_code_page, style->getFirstToken());
            note.type = errors::ErrorDetails::Type::note;
            note.token_span_end = style->getLastToken();
            err = addErrorDetailsWithCodePage(self, note);
            if (err != Parser::Error::Ok) return err;
        }
        err = skipAnyCommas(self);
        if (err != Parser::Error::Ok) return err;
    }

    ast::Node *x = nullptr;
    err = parseExpression(self, number_options, x);
    if (err != Parser::Error::Ok) return err;
    bool ignored_comma = false;
    err = parseOptionalToken(self, lex::Token::Id::comma, ignored_comma);
    if (err != Parser::Error::Ok) return err;
    ast::Node *y = nullptr;
    err = parseExpression(self, number_options, y);
    if (err != Parser::Error::Ok) return err;
    err = parseOptionalToken(self, lex::Token::Id::comma, ignored_comma);
    if (err != Parser::Error::Ok) return err;
    ast::Node *width = nullptr;
    err = parseExpression(self, number_options, width);
    if (err != Parser::Error::Ok) return err;
    err = parseOptionalToken(self, lex::Token::Id::comma, ignored_comma);
    if (err != Parser::Error::Ok) return err;
    ast::Node *height = nullptr;
    err = parseExpression(self, number_options, height);
    if (err != Parser::Error::Ok) return err;

    Parser::OptionalParamParser optional_param_parser;
    optional_param_parser.finished = false;
    optional_param_parser.parser = self;
    if (control != rc::Control::control) {
        Parser::OptionalParamParser::Options param_options;
        param_options.not_expression_allowed = true;
        style = nullptr;
        err = optional_param_parser.parse(param_options, style);
        if (err != Parser::Error::Ok) return err;
    }

    Parser::OptionalParamParser::Options not_expression_options;
    not_expression_options.not_expression_allowed = true;
    ast::Node *exstyle = nullptr;
    err = optional_param_parser.parse(not_expression_options, exstyle);
    if (err != Parser::Error::Ok) return err;

    ast::Node *help_id = nullptr;
    if (resource == rc::ResourceType::dialogex) {
        err = optional_param_parser.parse(Parser::OptionalParamParser::Options{}, help_id);
        if (err != Parser::Error::Ok) return err;
    } else {
        help_id = nullptr;
    }

    std::vector<ast::Node *> extra_data;
    std::optional<lex::Token> extra_data_begin = std::nullopt;
    std::optional<lex::Token> extra_data_end = std::nullopt;
    if (resource == rc::ResourceType::dialogex) {
        bool has_begin = false;
        err = parseOptionalToken(self, lex::Token::Id::begin, has_begin);
        if (err != Parser::Error::Ok) return err;
        if (has_begin) {
            extra_data_begin = self->state.token;
            err = parseRawDataBlock(self, extra_data);
            if (err != Parser::Error::Ok) return err;
            extra_data_end = self->state.token;
        }
    }

    ast::Node::ControlStatement *node = new ast::Node::ControlStatement;
    node->type = control_token;
    node->text = text;
    node->class_node = class_node;
    node->id = id;
    node->x = x;
    node->y = y;
    node->width = width;
    node->height = height;
    node->style = style;
    node->exstyle = exstyle;
    node->help_id = help_id;
    node->extra_data_begin = extra_data_begin;
    node->extra_data = std::move(extra_data);
    node->extra_data_end = extra_data_end;
    out = &node->base;
    return Parser::Error::Ok;
}

Parser::Error parseToolbarButtonStatement(Parser *self, ast::Node *&out) {
    lex::Token keyword_token;
    Parser::Error err = lookaheadToken(self, lex::Lexer::LexMethod::normal, keyword_token);
    if (err != Parser::Error::Ok) return err;
    std::optional<rc::ToolbarButton> maybe_button =
        lookupToolbarButton(keyword_token.slice(self->lexer->buffer));
    if (!maybe_button.has_value()) {
        out = nullptr;
        return Parser::Error::Ok;
    }
    rc::ToolbarButton button_type = *maybe_button;
    err = nextToken(self, lex::Lexer::LexMethod::normal);
    if (err != Parser::Error::Ok) return err;

    switch (button_type) {
    case rc::ToolbarButton::separator: {
        ast::Node::Literal *node = new ast::Node::Literal;
        node->token = keyword_token;
        out = &node->base;
        return Parser::Error::Ok;
    }
    case rc::ToolbarButton::button: {
        Parser::ParseExpressionOptions options;
        options.allowed_types = allowedTypes(false, true, false);
        ast::Node *button_id = nullptr;
        err = parseExpression(self, options, button_id);
        if (err != Parser::Error::Ok) return err;
        ast::Node::SimpleStatement *node = new ast::Node::SimpleStatement;
        node->identifier = keyword_token;
        node->value = button_id;
        out = &node->base;
        return Parser::Error::Ok;
    }
    }
    assert(false);
    return Parser::Error::Ok;
}

Parser::Error parseMenuItemStatement(
    Parser *self, rc::ResourceType resource, lex::Token top_level_menu_id_token, uint32_t nesting_level,
    ast::Node *&out) {
    lex::Token menuitem_token;
    Parser::Error err = lookaheadToken(self, lex::Lexer::LexMethod::normal, menuitem_token);
    if (err != Parser::Error::Ok) return err;
    std::optional<rc::MenuItem> maybe_menuitem =
        lookupMenuItem(menuitem_token.slice(self->lexer->buffer));
    if (!maybe_menuitem.has_value()) {
        out = nullptr;
        return Parser::Error::Ok;
    }
    rc::MenuItem menuitem = *maybe_menuitem;
    err = nextToken(self, lex::Lexer::LexMethod::normal);
    if (err != Parser::Error::Ok) return err;

    if (nesting_level > max_nested_menu_level) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::nested_resource_level_exceeds_max,
            top_level_menu_id_token);
        details.extra.resource = resource;
        err = addErrorDetails(self, details);
        if (err != Parser::Error::Ok) return err;
        errors::ErrorDetailsWithoutCodePage note = makeErrorDetails(
            errors::ErrorDetails::Error::nested_resource_level_exceeds_max, menuitem_token);
        note.type = errors::ErrorDetails::Type::note;
        note.extra.resource = resource;
        return addErrorDetailsAndFail(self, note);
    }

    if (resource == rc::ResourceType::menu) {
        switch (menuitem) {
        case rc::MenuItem::menuitem: {
            err = nextToken(self, lex::Lexer::LexMethod::normal);
            if (err != Parser::Error::Ok) return err;
            if (rc::isSeparator(self->state.token.slice(self->lexer->buffer))) {
                lex::Token separator_token = self->state.token;
                err = skipAnyCommas(self);
                if (err != Parser::Error::Ok) return err;
                ast::Node::MenuItemSeparator *node = new ast::Node::MenuItemSeparator;
                node->menuitem = menuitem_token;
                node->separator = separator_token;
                out = &node->base;
                return Parser::Error::Ok;
            } else {
                lex::Token text = self->state.token;
                if (!text.isStringLiteral()) {
                    errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                        errors::ErrorDetails::Error::expected_something_else, text);
                    errors::ErrorDetails::ExpectedTypes types;
                    types.string_literal = true;
                    details.extra.expected_types = types;
                    return addErrorDetailsAndFail(self, details);
                }
                err = skipAnyCommas(self);
                if (err != Parser::Error::Ok) return err;

                Parser::ParseExpressionOptions result_options;
                result_options.allowed_types = allowedTypes(false, true, false);
                ast::Node *result = nullptr;
                err = parseExpression(self, result_options, result);
                if (err != Parser::Error::Ok) return err;

                bool ignored_comma = false;
                err = parseOptionalToken(self, lex::Token::Id::comma, ignored_comma);
                if (err != Parser::Error::Ok) return err;

                std::vector<lex::Token> options;
                while (true) {
                    lex::Token option_token;
                    err = lookaheadToken(self, lex::Lexer::LexMethod::normal, option_token);
                    if (err != Parser::Error::Ok) return err;
                    if (!hasMenuItemOption(option_token.slice(self->lexer->buffer))) {
                        break;
                    }
                    err = nextToken(self, lex::Lexer::LexMethod::normal);
                    if (err != Parser::Error::Ok) return err;
                    options.push_back(option_token);
                    err = skipAnyCommas(self);
                    if (err != Parser::Error::Ok) return err;
                }

                ast::Node::MenuItem *node = new ast::Node::MenuItem;
                node->menuitem = menuitem_token;
                node->text = text;
                node->result = result;
                node->option_list = std::move(options);
                out = &node->base;
                return Parser::Error::Ok;
            }
        }
        case rc::MenuItem::popup: {
            err = nextToken(self, lex::Lexer::LexMethod::normal);
            if (err != Parser::Error::Ok) return err;
            lex::Token text = self->state.token;
            if (!text.isStringLiteral()) {
                errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                    errors::ErrorDetails::Error::expected_something_else, text);
                errors::ErrorDetails::ExpectedTypes types;
                types.string_literal = true;
                details.extra.expected_types = types;
                return addErrorDetailsAndFail(self, details);
            }
            err = skipAnyCommas(self);
            if (err != Parser::Error::Ok) return err;

            std::vector<lex::Token> options;
            while (true) {
                lex::Token option_token;
                err = lookaheadToken(self, lex::Lexer::LexMethod::normal, option_token);
                if (err != Parser::Error::Ok) return err;
                if (!hasMenuItemOption(option_token.slice(self->lexer->buffer))) {
                    break;
                }
                err = nextToken(self, lex::Lexer::LexMethod::normal);
                if (err != Parser::Error::Ok) return err;
                options.push_back(option_token);
                err = skipAnyCommas(self);
                if (err != Parser::Error::Ok) return err;
            }

            err = nextToken(self, lex::Lexer::LexMethod::normal);
            if (err != Parser::Error::Ok) return err;
            lex::Token begin_token = self->state.token;
            err = check(self, lex::Token::Id::begin);
            if (err != Parser::Error::Ok) return err;

            std::vector<ast::Node *> items;
            while (true) {
                ast::Node *item_node = nullptr;
                err = parseMenuItemStatement(
                    self, resource, top_level_menu_id_token, nesting_level + 1, item_node);
                if (err != Parser::Error::Ok) return err;
                if (item_node == nullptr) break;
                items.push_back(item_node);
            }

            err = nextToken(self, lex::Lexer::LexMethod::normal);
            if (err != Parser::Error::Ok) return err;
            lex::Token end_token = self->state.token;
            err = check(self, lex::Token::Id::end);
            if (err != Parser::Error::Ok) return err;

            if (items.empty()) {
                errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                    errors::ErrorDetails::Error::empty_menu_not_allowed, menuitem_token);
                return addErrorDetailsAndFail(self, details);
            }

            ast::Node::Popup *node = new ast::Node::Popup;
            node->popup = menuitem_token;
            node->text = text;
            node->option_list = std::move(options);
            node->begin_token = begin_token;
            node->items = std::move(items);
            node->end_token = end_token;
            out = &node->base;
            return Parser::Error::Ok;
        }
        }
        assert(false);
        return Parser::Error::Ok;
    }

    if (resource == rc::ResourceType::menuex) {
        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token text = self->state.token;
        if (!text.isStringLiteral()) {
            errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                errors::ErrorDetails::Error::expected_something_else, text);
            errors::ErrorDetails::ExpectedTypes types;
            types.string_literal = true;
            details.extra.expected_types = types;
            return addErrorDetailsAndFail(self, details);
        }

        Parser::OptionalParamParser param_parser;
        param_parser.finished = false;
        param_parser.parser = self;
        ast::Node *id = nullptr;
        ast::Node *item_type = nullptr;
        ast::Node *state_node = nullptr;
        err = param_parser.parse(Parser::OptionalParamParser::Options{}, id);
        if (err != Parser::Error::Ok) return err;
        err = param_parser.parse(Parser::OptionalParamParser::Options{}, item_type);
        if (err != Parser::Error::Ok) return err;
        err = param_parser.parse(Parser::OptionalParamParser::Options{}, state_node);
        if (err != Parser::Error::Ok) return err;

        if (menuitem == rc::MenuItem::menuitem) {
            bool ignored_comma = false;
            err = parseOptionalToken(self, lex::Token::Id::comma, ignored_comma);
            if (err != Parser::Error::Ok) return err;

            ast::Node::MenuItemEx *node = new ast::Node::MenuItemEx;
            node->menuitem = menuitem_token;
            node->text = text;
            node->id = id;
            node->type = item_type;
            node->state = state_node;
            out = &node->base;
            return Parser::Error::Ok;
        }

        ast::Node *help_id = nullptr;
        err = param_parser.parse(Parser::OptionalParamParser::Options{}, help_id);
        if (err != Parser::Error::Ok) return err;

        bool ignored_comma = false;
        err = parseOptionalToken(self, lex::Token::Id::comma, ignored_comma);
        if (err != Parser::Error::Ok) return err;

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token begin_token = self->state.token;
        err = check(self, lex::Token::Id::begin);
        if (err != Parser::Error::Ok) return err;

        std::vector<ast::Node *> items;
        while (true) {
            ast::Node *item_node = nullptr;
            err = parseMenuItemStatement(
                self, resource, top_level_menu_id_token, nesting_level + 1, item_node);
            if (err != Parser::Error::Ok) return err;
            if (item_node == nullptr) break;
            items.push_back(item_node);
        }

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token end_token = self->state.token;
        err = check(self, lex::Token::Id::end);
        if (err != Parser::Error::Ok) return err;

        if (items.empty()) {
            errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                errors::ErrorDetails::Error::empty_menu_not_allowed, menuitem_token);
            return addErrorDetailsAndFail(self, details);
        }

        ast::Node::PopupEx *node = new ast::Node::PopupEx;
        node->popup = menuitem_token;
        node->text = text;
        node->id = id;
        node->type = item_type;
        node->state = state_node;
        node->help_id = help_id;
        node->begin_token = begin_token;
        node->items = std::move(items);
        node->end_token = end_token;
        out = &node->base;
        return Parser::Error::Ok;
    }

    assert(false);
    return Parser::Error::Ok;
}

Parser::Error parseVersionStatement(Parser *self, ast::Node *&out) {
    lex::Token type_token;
    Parser::Error err = lookaheadToken(self, lex::Lexer::LexMethod::normal, type_token);
    if (err != Parser::Error::Ok) return err;
    std::optional<rc::VersionInfo> maybe_statement_type =
        lookupVersionInfo(type_token.slice(self->lexer->buffer));
    if (!maybe_statement_type.has_value()) {
        out = nullptr;
        return Parser::Error::Ok;
    }
    rc::VersionInfo statement_type = *maybe_statement_type;
    err = nextToken(self, lex::Lexer::LexMethod::normal);
    if (err != Parser::Error::Ok) return err;
    switch (statement_type) {
    case rc::VersionInfo::file_version:
    case rc::VersionInfo::product_version: {
        std::vector<ast::Node *> parts;
        while (true) {
            Parser::ParseExpressionOptions options;
            options.allowed_types = allowedTypes(false, true, false);
            ast::Node *value = nullptr;
            err = parseExpression(self, options, value);
            if (err != Parser::Error::Ok) return err;
            parts.push_back(value);

            if (parts.size() == 4) break;
            bool has_comma = false;
            err = parseOptionalToken(self, lex::Token::Id::comma, has_comma);
            if (err != Parser::Error::Ok) return err;
            if (!has_comma) break;
        }

        ast::Node::VersionStatement *node = new ast::Node::VersionStatement;
        node->type = type_token;
        node->parts = std::move(parts);
        out = &node->base;
        return Parser::Error::Ok;
    }
    default: {
        Parser::ParseExpressionOptions options;
        options.allowed_types = allowedTypes(false, true, false);
        ast::Node *value = nullptr;
        err = parseExpression(self, options, value);
        if (err != Parser::Error::Ok) return err;
        ast::Node::SimpleStatement *node = new ast::Node::SimpleStatement;
        node->identifier = type_token;
        node->value = value;
        out = &node->base;
        return Parser::Error::Ok;
    }
    }
}

Parser::Error parseVersionBlockOrValue(
    Parser *self, lex::Token top_level_version_id_token, uint32_t nesting_level,
    ast::Node *&out) {
    lex::Token keyword_token;
    Parser::Error err = lookaheadToken(self, lex::Lexer::LexMethod::normal, keyword_token);
    if (err != Parser::Error::Ok) return err;
    std::optional<rc::VersionBlock> maybe_keyword =
        lookupVersionBlock(keyword_token.slice(self->lexer->buffer));
    if (!maybe_keyword.has_value()) {
        out = nullptr;
        return Parser::Error::Ok;
    }
    rc::VersionBlock keyword = *maybe_keyword;
    err = nextToken(self, lex::Lexer::LexMethod::normal);
    if (err != Parser::Error::Ok) return err;

    if (nesting_level > max_nested_version_level) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::nested_resource_level_exceeds_max,
            top_level_version_id_token);
        details.extra.resource = rc::ResourceType::versioninfo;
        err = addErrorDetails(self, details);
        if (err != Parser::Error::Ok) return err;
        errors::ErrorDetailsWithoutCodePage note = makeErrorDetails(
            errors::ErrorDetails::Error::nested_resource_level_exceeds_max, keyword_token);
        note.type = errors::ErrorDetails::Type::note;
        note.extra.resource = rc::ResourceType::versioninfo;
        return addErrorDetailsAndFail(self, note);
    }

    err = nextToken(self, lex::Lexer::LexMethod::normal);
    if (err != Parser::Error::Ok) return err;
    lex::Token key = self->state.token;
    if (!key.isStringLiteral()) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::expected_something_else, key);
        errors::ErrorDetails::ExpectedTypes types;
        types.string_literal = true;
        details.extra.expected_types = types;
        return addErrorDetailsAndFail(self, details);
    }
    bool had_comma_before_first_value = false;
    err = parseOptionalToken(self, lex::Token::Id::comma, had_comma_before_first_value);
    if (err != Parser::Error::Ok) return err;
    err = skipAnyCommas(self);
    if (err != Parser::Error::Ok) return err;

    std::vector<ast::Node *> values;
    err = parseBlockValuesList(self, had_comma_before_first_value, values);
    if (err != Parser::Error::Ok) return err;

    switch (keyword) {
    case rc::VersionBlock::block: {
        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token begin_token = self->state.token;
        err = check(self, lex::Token::Id::begin);
        if (err != Parser::Error::Ok) return err;

        std::vector<ast::Node *> children;
        while (true) {
            ast::Node *value_node = nullptr;
            err = parseVersionBlockOrValue(
                self, top_level_version_id_token, nesting_level + 1, value_node);
            if (err != Parser::Error::Ok) return err;
            if (value_node == nullptr) break;
            children.push_back(value_node);
        }

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        lex::Token end_token = self->state.token;
        err = check(self, lex::Token::Id::end);
        if (err != Parser::Error::Ok) return err;

        ast::Node::Block *node = new ast::Node::Block;
        node->identifier = keyword_token;
        node->key = key;
        node->values = std::move(values);
        node->begin_token = begin_token;
        node->children = std::move(children);
        node->end_token = end_token;
        out = &node->base;
        return Parser::Error::Ok;
    }
    case rc::VersionBlock::value: {
        ast::Node::BlockValue *node = new ast::Node::BlockValue;
        node->identifier = keyword_token;
        node->key = key;
        node->values = std::move(values);
        out = &node->base;
        return Parser::Error::Ok;
    }
    }
    assert(false);
    return Parser::Error::Ok;
}

Parser::Error parseBlockValuesList(
    Parser *self, bool had_comma_before_first_value, std::vector<ast::Node *> &out) {
    std::vector<ast::Node *> values;
    bool seen_number = false;
    ast::Node *first_string_value = nullptr;
    while (true) {
        lex::Token lookahead_token;
        Parser::Error err = lookaheadToken(self, lex::Lexer::LexMethod::normal, lookahead_token);
        if (err != Parser::Error::Ok) return err;
        bool is_value_start = false;
        switch (lookahead_token.id) {
        case lex::Token::Id::operator_:
        case lex::Token::Id::number:
        case lex::Token::Id::open_paren:
        case lex::Token::Id::quoted_ascii_string:
        case lex::Token::Id::quoted_wide_string:
            is_value_start = true;
            break;
        default:
            break;
        }
        if (!is_value_start) break;

        Parser::ParseExpressionOptions options;
        ast::Node *value = nullptr;
        err = parseExpression(self, options, value);
        if (err != Parser::Error::Ok) return err;

        if (value->isNumberExpression()) {
            seen_number = true;
        } else if (first_string_value == nullptr) {
            assert(value->isStringLiteral());
            first_string_value = value;
        }

        bool has_trailing_comma = false;
        err = parseOptionalToken(self, lex::Token::Id::comma, has_trailing_comma);
        if (err != Parser::Error::Ok) return err;
        err = skipAnyCommas(self);
        if (err != Parser::Error::Ok) return err;

        ast::Node::BlockValueValue *value_value = new ast::Node::BlockValueValue;
        value_value->expression = value;
        value_value->trailing_comma = has_trailing_comma;
        values.push_back(&value_value->base);
    }
    if (seen_number && first_string_value != nullptr) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::rc_would_miscompile_version_value_byte_count,
            first_string_value->getFirstToken());
        details.type = errors::ErrorDetails::Type::warning;
        details.token_span_start = values[0]->getFirstToken();
        details.token_span_end = values[values.size() - 1]->getLastToken();
        Parser::Error err = addErrorDetails(self, details);
        if (err != Parser::Error::Ok) return err;
        errors::ErrorDetailsWithoutCodePage note = makeErrorDetails(
            errors::ErrorDetails::Error::rc_would_miscompile_version_value_byte_count,
            first_string_value->getFirstToken());
        note.type = errors::ErrorDetails::Type::note;
        note.token_span_start = values[0]->getFirstToken();
        note.token_span_end = values[values.size() - 1]->getLastToken();
        note.print_source_line = false;
        err = addErrorDetails(self, note);
        if (err != Parser::Error::Ok) return err;
    }
    if (!had_comma_before_first_value && values.size() > 0 &&
        values[0]->cast<ast::Node::Id::block_value_value>()->expression->isStringLiteral()) {
        lex::Token token = values[0]
                               ->cast<ast::Node::Id::block_value_value>()
                               ->expression->cast<ast::Node::Id::literal>()
                               ->token;
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::rc_would_miscompile_version_value_padding, token);
        details.type = errors::ErrorDetails::Type::warning;
        Parser::Error err = addErrorDetails(self, details);
        if (err != Parser::Error::Ok) return err;
        errors::ErrorDetailsWithoutCodePage note = makeErrorDetails(
            errors::ErrorDetails::Error::rc_would_miscompile_version_value_padding, token);
        note.type = errors::ErrorDetails::Type::note;
        note.print_source_line = false;
        err = addErrorDetails(self, note);
        if (err != Parser::Error::Ok) return err;
    }
    out = std::move(values);
    return Parser::Error::Ok;
}

bool numberExpressionContainsAnyLSuffixes(
    ast::Node *expression_node, std::string_view source,
    const ast::CodePageLookup *code_page_lookup) {
    return compile::Compiler::evaluateNumberExpression(
               expression_node, source, code_page_lookup)
        .is_long;
}

Parser::Error parseLanguageStatement(Parser *self, ast::Node *&out) {
    lex::Token language_token = self->state.token;

    Parser::ParseExpressionOptions number_options;
    number_options.allowed_types = allowedTypes(false, true, false);
    ast::Node *primary_language = nullptr;
    Parser::Error err = parseExpression(self, number_options, primary_language);
    if (err != Parser::Error::Ok) return err;

    err = nextToken(self, lex::Lexer::LexMethod::normal);
    if (err != Parser::Error::Ok) return err;
    err = check(self, lex::Token::Id::comma);
    if (err != Parser::Error::Ok) return err;

    ast::Node *sublanguage = nullptr;
    err = parseExpression(self, number_options, sublanguage);
    if (err != Parser::Error::Ok) return err;

    if (numberExpressionContainsAnyLSuffixes(
            primary_language, self->lexer->buffer, &self->state.input_code_page_lookup)) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::rc_would_error_u16_with_l_suffix,
            primary_language->getFirstToken());
        details.type = errors::ErrorDetails::Type::warning;
        details.token_span_end = primary_language->getLastToken();
        details.extra.statement_with_u16_param =
            errors::ErrorDetails::StatementWithU16Param::language;
        err = addErrorDetails(self, details);
        if (err != Parser::Error::Ok) return err;
        errors::ErrorDetailsWithoutCodePage note = makeErrorDetails(
            errors::ErrorDetails::Error::rc_would_error_u16_with_l_suffix,
            primary_language->getFirstToken());
        note.print_source_line = false;
        note.type = errors::ErrorDetails::Type::note;
        note.token_span_end = primary_language->getLastToken();
        note.extra.statement_with_u16_param =
            errors::ErrorDetails::StatementWithU16Param::language;
        err = addErrorDetails(self, note);
        if (err != Parser::Error::Ok) return err;
    }
    if (numberExpressionContainsAnyLSuffixes(
            sublanguage, self->lexer->buffer, &self->state.input_code_page_lookup)) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::rc_would_error_u16_with_l_suffix,
            sublanguage->getFirstToken());
        details.type = errors::ErrorDetails::Type::warning;
        details.token_span_end = sublanguage->getLastToken();
        details.extra.statement_with_u16_param =
            errors::ErrorDetails::StatementWithU16Param::language;
        err = addErrorDetails(self, details);
        if (err != Parser::Error::Ok) return err;
        errors::ErrorDetailsWithoutCodePage note = makeErrorDetails(
            errors::ErrorDetails::Error::rc_would_error_u16_with_l_suffix,
            sublanguage->getFirstToken());
        note.print_source_line = false;
        note.type = errors::ErrorDetails::Type::note;
        note.token_span_end = sublanguage->getLastToken();
        note.extra.statement_with_u16_param =
            errors::ErrorDetails::StatementWithU16Param::language;
        err = addErrorDetails(self, note);
        if (err != Parser::Error::Ok) return err;
    }

    ast::Node::LanguageStatement *node = new ast::Node::LanguageStatement;
    node->language_token = language_token;
    node->primary_language_id = primary_language;
    node->sublanguage_id = sublanguage;
    out = &node->base;
    return Parser::Error::Ok;
}

Parser::Error lookaheadCouldBeNumberExpression(
    Parser *self, NotAllowed not_allowed, bool &out) {
    lex::Token lookahead_token;
    Parser::Error err = lookaheadToken(self, lex::Lexer::LexMethod::normal, lookahead_token);
    if (err != Parser::Error::Ok) return err;
    switch (lookahead_token.id) {
    case lex::Token::Id::literal:
        if (not_allowed == NotAllowed::not_allowed) {
            out = utils::asciiEqlIgnoreCase(
                "NOT", lookahead_token.slice(self->lexer->buffer));
            return Parser::Error::Ok;
        }
        out = false;
        return Parser::Error::Ok;
    case lex::Token::Id::number:
        out = true;
        return Parser::Error::Ok;
    case lex::Token::Id::open_paren:
        out = true;
        return Parser::Error::Ok;
    case lex::Token::Id::operator_: {
        const char operator_char = lookahead_token.slice(self->lexer->buffer)[0];
        out = operator_char == '+';
        return Parser::Error::Ok;
    }
    default:
        out = false;
        return Parser::Error::Ok;
    }
}

Parser::Error parsePrimary(
    Parser *self, Parser::ParseExpressionOptions options, ast::Node *&out) {
    Parser::Error err = nextToken(self, lex::Lexer::LexMethod::normal);
    if (err != Parser::Error::Ok) return err;
    lex::Token first_token = self->state.token;
    bool is_close_paren_expression = false;
    bool is_unary_plus_expression = false;
    switch (self->state.token.id) {
    case lex::Token::Id::quoted_ascii_string:
    case lex::Token::Id::quoted_wide_string: {
        if (!options.allowed_types.string) {
            return addErrorDetailsAndFail(self, options.toErrorDetails(self->state.token));
        }
        ast::Node::Literal *node = new ast::Node::Literal;
        node->token = self->state.token;
        out = &node->base;
        return Parser::Error::Ok;
    }
    case lex::Token::Id::literal: {
        if (options.can_contain_not_expressions &&
            utils::asciiEqlIgnoreCase(
                "NOT", self->state.token.slice(self->lexer->buffer))) {
            lex::Token not_token = self->state.token;
            err = nextToken(self, lex::Lexer::LexMethod::normal);
            if (err != Parser::Error::Ok) return err;
            err = check(self, lex::Token::Id::number);
            if (err != Parser::Error::Ok) return err;
            if (!options.allowed_types.number) {
                return addErrorDetailsAndFail(self, options.toErrorDetails(self->state.token));
            }
            ast::Node::NotExpression *node = new ast::Node::NotExpression;
            node->not_token = not_token;
            node->number_token = self->state.token;
            out = &node->base;
            return Parser::Error::Ok;
        }
        if (!options.allowed_types.literal) {
            return addErrorDetailsAndFail(self, options.toErrorDetails(self->state.token));
        }
        ast::Node::Literal *node = new ast::Node::Literal;
        node->token = self->state.token;
        out = &node->base;
        return Parser::Error::Ok;
    }
    case lex::Token::Id::number: {
        if (!options.allowed_types.number) {
            return addErrorDetailsAndFail(self, options.toErrorDetails(self->state.token));
        }
        ast::Node::Literal *node = new ast::Node::Literal;
        node->token = self->state.token;
        out = &node->base;
        return Parser::Error::Ok;
    }
    case lex::Token::Id::open_paren: {
        lex::Token open_paren_token = self->state.token;

        Parser::ParseExpressionOptions nested_options;
        nested_options.is_known_to_be_number_expression = true;
        nested_options.can_contain_not_expressions = options.can_contain_not_expressions;
        nested_options.nesting_context = incrementNestingContext(
            options.nesting_context, first_token, open_paren_token);
        nested_options.allowed_types = allowedTypes(false, true, false);
        ast::Node *expression = nullptr;
        err = parseExpression(self, nested_options, expression);
        if (err != Parser::Error::Ok) return err;

        err = nextToken(self, lex::Lexer::LexMethod::normal);
        if (err != Parser::Error::Ok) return err;
        err = check(self, lex::Token::Id::close_paren);
        if (err != Parser::Error::Ok) return err;

        if (!options.allowed_types.number) {
            return addErrorDetailsAndFail(self, options.toErrorDetails(open_paren_token));
        }
        ast::Node::GroupedExpression *node = new ast::Node::GroupedExpression;
        node->open_token = open_paren_token;
        node->expression = expression;
        node->close_token = self->state.token;
        out = &node->base;
        return Parser::Error::Ok;
    }
    case lex::Token::Id::close_paren:
        if (!options.is_known_to_be_number_expression) {
            is_close_paren_expression = true;
        }
        break;
    case lex::Token::Id::operator_: {
        const char operator_char = self->state.token.slice(self->lexer->buffer)[0];
        if (operator_char == '+') {
            is_unary_plus_expression = true;
        }
        break;
    }
    default:
        break;
    }

    err = addErrorDetails(self, options.toErrorDetails(self->state.token));
    if (err != Parser::Error::Ok) return err;
    if (is_close_paren_expression) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::close_paren_expression, self->state.token);
        details.type = errors::ErrorDetails::Type::note;
        details.print_source_line = false;
        err = addErrorDetails(self, details);
        if (err != Parser::Error::Ok) return err;
    }
    if (is_unary_plus_expression) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::unary_plus_expression, self->state.token);
        details.type = errors::ErrorDetails::Type::note;
        details.print_source_line = false;
        err = addErrorDetails(self, details);
        if (err != Parser::Error::Ok) return err;
    }
    return Parser::Error::ParseError;
}

Parser::Error parseExpression(
    Parser *self, Parser::ParseExpressionOptions options, ast::Node *&out) {
    if (options.nesting_context.level > max_nested_expression_level) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::nested_expression_level_exceeds_max,
            options.nesting_context.first_token.value());
        Parser::Error err = addErrorDetails(self, details);
        if (err != Parser::Error::Ok) return err;
        errors::ErrorDetailsWithoutCodePage note = makeErrorDetails(
            errors::ErrorDetails::Error::nested_expression_level_exceeds_max,
            options.nesting_context.last_token.value());
        note.type = errors::ErrorDetails::Type::note;
        return addErrorDetailsAndFail(self, note);
    }
    ast::Node *expr = nullptr;
    Parser::Error err = parsePrimary(self, options, expr);
    if (err != Parser::Error::Ok) return err;
    lex::Token first_token = expr->getFirstToken();

    if (!expr->isNumberExpression()) {
        out = expr;
        return Parser::Error::Ok;
    }

    while (true) {
        bool has_operator = false;
        err = parseOptionalTokenAdvanced(
            self, lex::Token::Id::operator_, lex::Lexer::LexMethod::normal_expect_operator,
            has_operator);
        if (err != Parser::Error::Ok) return err;
        if (!has_operator) break;

        lex::Token operator_token = self->state.token;
        Parser::ParseExpressionOptions rhs_options;
        rhs_options.is_known_to_be_number_expression = true;
        rhs_options.can_contain_not_expressions = options.can_contain_not_expressions;
        rhs_options.nesting_context = incrementNestingContext(
            options.nesting_context, first_token, operator_token);
        rhs_options.allowed_types = options.allowed_types;
        ast::Node *rhs_node = nullptr;
        err = parsePrimary(self, rhs_options, rhs_node);
        if (err != Parser::Error::Ok) return err;

        if (!rhs_node->isNumberExpression()) {
            errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
                errors::ErrorDetails::Error::expected_something_else,
                rhs_node->getFirstToken());
            details.token_span_end = rhs_node->getLastToken();
            errors::ErrorDetails::ExpectedTypes types;
            types.number = true;
            types.number_expression = true;
            details.extra.expected_types = types;
            return addErrorDetailsAndFail(self, details);
        }

        ast::Node::BinaryExpression *node = new ast::Node::BinaryExpression;
        node->left = expr;
        node->operator_token = operator_token;
        node->right = rhs_node;
        expr = &node->base;
    }

    out = expr;
    return Parser::Error::Ok;
}

Parser::Error skipAnyCommas(Parser *self) {
    while (true) {
        bool has_comma = false;
        Parser::Error err = parseOptionalToken(self, lex::Token::Id::comma, has_comma);
        if (err != Parser::Error::Ok) return err;
        if (!has_comma) break;
    }
    return Parser::Error::Ok;
}

Parser::Error parseOptionalToken(Parser *self, lex::Token::Id id, bool &out) {
    return parseOptionalTokenAdvanced(self, id, lex::Lexer::LexMethod::normal, out);
}

Parser::Error parseOptionalTokenAdvanced(
    Parser *self, lex::Token::Id id, lex::Lexer::LexMethod method, bool &out) {
    lex::Token maybe_token;
    Parser::Error err = lookaheadToken(self, method, maybe_token);
    if (err != Parser::Error::Ok) return err;
    if (maybe_token.id != id) {
        out = false;
        return Parser::Error::Ok;
    }
    err = nextToken(self, method);
    if (err != Parser::Error::Ok) return err;
    out = true;
    return Parser::Error::Ok;
}

Parser::Error addErrorDetailsWithCodePage(Parser *self, errors::ErrorDetails details) {
    errors::AllocatorError err = self->state.diagnostics->append(std::move(details));
    if (err == errors::AllocatorError::OutOfMemory) return Parser::Error::OutOfMemory;
    return Parser::Error::Ok;
}

Parser::Error addErrorDetailsWithCodePageAndFail(Parser *self, errors::ErrorDetails details) {
    Parser::Error err = addErrorDetailsWithCodePage(self, std::move(details));
    if (err != Parser::Error::Ok) return err;
    return Parser::Error::ParseError;
}

Parser::Error addErrorDetails(
    Parser *self, errors::ErrorDetailsWithoutCodePage details_without_code_page) {
    errors::ErrorDetails details;
    details.err = details_without_code_page.err;
    details.code_page =
        self->state.input_code_page_lookup.getForToken(details_without_code_page.token);
    details.token = details_without_code_page.token;
    details.token_span_start = details_without_code_page.token_span_start;
    details.token_span_end = details_without_code_page.token_span_end;
    details.type = details_without_code_page.type;
    details.print_source_line = details_without_code_page.print_source_line;
    details.extra = details_without_code_page.extra;
    return addErrorDetailsWithCodePage(self, details);
}

Parser::Error addErrorDetailsAndFail(
    Parser *self, errors::ErrorDetailsWithoutCodePage details_without_code_page) {
    Parser::Error err = addErrorDetails(self, details_without_code_page);
    if (err != Parser::Error::Ok) return err;
    return Parser::Error::ParseError;
}

Parser::Error nextToken(Parser *self, lex::Lexer::LexMethod method) {
    while (true) {
        lex::Token token;
        lex::LexError lex_err = self->lexer->next(method, token);
        if (lex_err == lex::LexError::Ok) {
            self->state.token = token;
            break;
        }
        switch (lex_err) {
        case lex::LexError::CodePagePragmaInIncludedFile: {
            errors::ErrorDetails details = self->lexer->getErrorDetails(lex_err);
            details.type = errors::ErrorDetails::Type::warning;
            Parser::Error err = addErrorDetailsWithCodePage(self, std::move(details));
            if (err != Parser::Error::Ok) return err;
            continue;
        }
        case lex::LexError::CodePagePragmaInvalidCodePage: {
            errors::ErrorDetails details = self->lexer->getErrorDetails(lex_err);
            if (!self->options.warn_instead_of_error_on_invalid_code_page) {
                return addErrorDetailsWithCodePageAndFail(self, std::move(details));
            }
            details.type = errors::ErrorDetails::Type::warning;
            Parser::Error err = addErrorDetailsWithCodePage(self, std::move(details));
            if (err != Parser::Error::Ok) return err;
            continue;
        }
        case lex::LexError::InvalidDigitCharacterInNumberLiteral: {
            errors::ErrorDetails details = self->lexer->getErrorDetails(lex_err);
            Parser::Error err = addErrorDetailsWithCodePage(self, details);
            if (err != Parser::Error::Ok) return err;
            errors::ErrorDetails note = makeErrorDetailsWithCodePage(
                details.err, self->lexer->current_code_page, details.token);
            note.type = errors::ErrorDetails::Type::note;
            note.print_source_line = false;
            return addErrorDetailsWithCodePageAndFail(self, std::move(note));
        }
        default: {
            errors::ErrorDetails details = self->lexer->getErrorDetails(lex_err);
            return addErrorDetailsWithCodePageAndFail(self, std::move(details));
        }
        }
    }
    if (self->state.input_code_page_lookup.setForToken(
            self->state.token, self->lexer->current_code_page) ==
        ast::AllocatorError::OutOfMemory) {
        return Parser::Error::OutOfMemory;
    }
    const bool is_disjoint_code_page =
        self->options.disjoint_code_page && self->lexer->seen_pragma_code_pages == 1;
    code_pages::SupportedCodePage output_code_page = is_disjoint_code_page
        ? self->state.output_code_page_lookup.default_code_page
        : self->lexer->current_code_page;

    if (is_disjoint_code_page && !self->state.warned_about_disjoint_code_page) {
        lex::Token last_token = self->lexer->last_pragma_code_page_token.value();
        errors::ErrorDetails details = makeErrorDetailsWithCodePage(
            errors::ErrorDetails::Error::disjoint_code_page,
            self->state.input_code_page_lookup.getForLineNum(last_token.line_number),
            last_token);
        details.type = errors::ErrorDetails::Type::warning;
        Parser::Error err = addErrorDetailsWithCodePage(self, std::move(details));
        if (err != Parser::Error::Ok) return err;
        errors::ErrorDetails note = makeErrorDetailsWithCodePage(
            errors::ErrorDetails::Error::disjoint_code_page,
            self->state.input_code_page_lookup.getForLineNum(last_token.line_number),
            last_token);
        note.type = errors::ErrorDetails::Type::note;
        note.print_source_line = false;
        err = addErrorDetailsWithCodePage(self, std::move(note));
        if (err != Parser::Error::Ok) return err;
        self->state.warned_about_disjoint_code_page = true;
    }

    if (self->state.output_code_page_lookup.setForToken(
            self->state.token, output_code_page) == ast::AllocatorError::OutOfMemory) {
        return Parser::Error::OutOfMemory;
    }
    return Parser::Error::Ok;
}

Parser::Error lookaheadToken(Parser *self, lex::Lexer::LexMethod method, lex::Token &out) {
    self->state.lookahead_lexer = *self->lexer;
    while (true) {
        lex::Token token;
        lex::LexError lex_err = self->state.lookahead_lexer.next(method, token);
        switch (lex_err) {
        case lex::LexError::Ok:
            out = token;
            return Parser::Error::Ok;
        case lex::LexError::CodePagePragmaInIncludedFile:
            continue;
        default: {
            errors::ErrorDetails details =
                self->state.lookahead_lexer.getErrorDetails(lex_err);
            return addErrorDetailsWithCodePageAndFail(self, std::move(details));
        }
        }
    }
}

std::string_view tokenSlice(Parser *self) {
    return self->state.token.slice(self->lexer->buffer);
}

Parser::Error checkId(Parser *self) {
    switch (self->state.token.id) {
    case lex::Token::Id::literal:
        return Parser::Error::Ok;
    default: {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::expected_token, self->state.token);
        details.extra.expected = lex::Token::Id::literal;
        return addErrorDetailsAndFail(self, details);
    }
    }
}

Parser::Error check(Parser *self, lex::Token::Id expected_token_id) {
    if (self->state.token.id != expected_token_id) {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::expected_token, self->state.token);
        details.extra.expected = expected_token_id;
        return addErrorDetailsAndFail(self, details);
    }
    return Parser::Error::Ok;
}

Parser::Error checkResource(Parser *self, rc::ResourceType &out) {
    switch (self->state.token.id) {
    case lex::Token::Id::literal:
        out = rc::fromString(literals::SourceBytes{
            self->state.token.slice(self->lexer->buffer),
            self->lexer->current_code_page});
        return Parser::Error::Ok;
    default: {
        errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
            errors::ErrorDetails::Error::expected_token, self->state.token);
        details.extra.expected = lex::Token::Id::literal;
        return addErrorDetailsAndFail(self, details);
    }
    }
}

} // namespace

Parser Parser::init(lex::Lexer *lexer, Options options) {
    Parser self{};
    self.lexer = lexer;
    self.options = options;
    return self;
}

Parser::Error Parser::parse(errors::Diagnostics *diagnostics, ast::Tree *&out) {
    this->state.token = lex::Token{};
    this->state.lookahead_lexer = lex::Lexer{};
    this->state.diagnostics = diagnostics;
    this->state.input_code_page_lookup =
        ast::CodePageLookup::init(this->lexer->default_code_page);
    this->state.output_code_page_lookup =
        ast::CodePageLookup::init(this->lexer->default_code_page);
    this->state.warned_about_disjoint_code_page = false;

    ast::Node *parsed_root = nullptr;
    Parser::Error err = parseRoot(this, parsed_root);
    if (err != Parser::Error::Ok) return err;

    ast::Tree *tree = new ast::Tree;
    tree->node = parsed_root;
    tree->input_code_pages = this->state.input_code_page_lookup;
    tree->output_code_pages = this->state.output_code_page_lookup;
    tree->source = this->lexer->buffer;
    out = tree;
    return Parser::Error::Ok;
}

errors::ErrorDetailsWithoutCodePage Parser::ParseExpressionOptions::toErrorDetails(
    lex::Token token) const {
    errors::ErrorDetails::ExpectedTypes expected_types;
    if (this->expected_types_override.has_value()) {
        expected_types = *this->expected_types_override;
    } else {
        expected_types.number = this->allowed_types.number;
        expected_types.number_expression = this->allowed_types.number;
        expected_types.string_literal =
            this->allowed_types.string && !this->is_known_to_be_number_expression;
        expected_types.literal =
            this->allowed_types.literal && !this->is_known_to_be_number_expression;
    }
    errors::ErrorDetailsWithoutCodePage details = makeErrorDetails(
        errors::ErrorDetails::Error::expected_something_else, token);
    details.extra.expected_types = expected_types;
    return details;
}

Parser::Error Parser::OptionalParamParser::parse(Options options, ast::Node *&out) {
    if (this->finished) {
        out = nullptr;
        return Parser::Error::Ok;
    }
    bool has_comma = false;
    Parser::Error err =
        parseOptionalToken(this->parser, lex::Token::Id::comma, has_comma);
    if (err != Parser::Error::Ok) return err;
    if (!has_comma) {
        this->finished = true;
        out = nullptr;
        return Parser::Error::Ok;
    }
    NotAllowed not_allowed =
        options.not_expression_allowed ? NotAllowed::not_allowed : NotAllowed::not_disallowed;
    bool could_be_number_expression = false;
    err = lookaheadCouldBeNumberExpression(this->parser, not_allowed, could_be_number_expression);
    if (err != Parser::Error::Ok) return err;
    if (could_be_number_expression) {
        Parser::ParseExpressionOptions expression_options;
        expression_options.allowed_types = allowedTypes(false, true, false);
        expression_options.can_contain_not_expressions = options.not_expression_allowed;
        ast::Node *node = nullptr;
        err = parseExpression(this->parser, expression_options, node);
        if (err != Parser::Error::Ok) return err;
        out = node;
        return Parser::Error::Ok;
    }
    out = nullptr;
    return Parser::Error::Ok;
}

} // namespace parse
} // namespace rc
