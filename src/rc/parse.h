#pragma once

#include <cstdint>
#include <optional>

#include "rc/ast.h"
#include "rc/errors.h"
#include "rc/lex.h"

namespace rc {
namespace parse {

constexpr uint32_t max_nested_menu_level = 512;
constexpr uint32_t max_nested_version_level = 512;
constexpr uint32_t max_nested_expression_level = 200;

struct Parser {
    enum class Error { Ok, ParseError, OutOfMemory };

    struct Options {
        bool warn_instead_of_error_on_invalid_code_page = false;
        bool disjoint_code_page = false;
    };

    struct State {
        lex::Token token;
        lex::Lexer lookahead_lexer;
        errors::Diagnostics *diagnostics;
        ast::CodePageLookup input_code_page_lookup;
        ast::CodePageLookup output_code_page_lookup;
        bool warned_about_disjoint_code_page;
    };

    struct ParseExpressionOptions {
        struct AllowedTypes {
            bool literal = false;
            bool number = false;
            bool string = false;
        };
        struct NestingContext {
            std::optional<lex::Token> first_token = std::nullopt;
            std::optional<lex::Token> last_token = std::nullopt;
            uint32_t level = 0;
        };

        bool is_known_to_be_number_expression = false;
        bool can_contain_not_expressions = false;
        NestingContext nesting_context = {};
        AllowedTypes allowed_types = {true, true, true};
        std::optional<errors::ErrorDetails::ExpectedTypes> expected_types_override = std::nullopt;

        errors::ErrorDetailsWithoutCodePage toErrorDetails(lex::Token token) const;
    };

    struct OptionalParamParser {
        struct Options {
            bool not_expression_allowed = false;
        };

        bool finished = false;
        Parser *parser;

        Error parse(Options options, ast::Node *&out);
    };

    lex::Lexer *lexer;
    State state;
    Options options;

    static Parser init(lex::Lexer *lexer, Options options);
    Error parse(errors::Diagnostics *diagnostics, ast::Tree *&out);
};

} // namespace parse
} // namespace rc
