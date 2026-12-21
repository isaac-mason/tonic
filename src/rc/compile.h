#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "rc/ast.h"
#include "rc/code_pages.h"
#include "rc/errors.h"
#include "rc/lex.h"
#include "rc/literals.h"
#include "rc/rc.h"
#include "rc/res.h"
#include "rc/source_mapping.h"
#include "rc/utils.h"

namespace rc {
namespace compile {

enum class CompileError {
    Ok,
    OutOfMemory,
    ParseError,
    CompileFailed,
    WriteFailed,
    FileNotFound,
    AccessDenied,
    PermissionDenied,
    IsDir,
    InvalidHeader,
    UnexpectedEOF,
    NoSpaceLeft,
    Overflow,
    StringAlreadyDefined,
    BadPathName,
    IdNonAsciiOrdinal,
    TypeNonAsciiOrdinal,
    MissingValue,
};

struct Compiler;
struct Dependencies;

struct CompileOptions {
    utils::Dir cwd;
    errors::Diagnostics *diagnostics;
    source_mapping::SourceMappings *source_mappings = nullptr;
    Dependencies *dependencies = nullptr;
    code_pages::SupportedCodePage default_code_page = code_pages::SupportedCodePage::windows1252;
    bool disjoint_code_page = false;
    bool ignore_include_env_var = false;
    std::vector<std::string_view> extra_include_paths;
    std::vector<std::string_view> system_include_paths;
    std::optional<uint16_t> default_language_id = std::nullopt;
    bool verbose = false;
    bool null_terminate_string_table_strings = false;
    uint16_t max_string_literal_codepoints = lex::default_max_string_literal_codepoints;
    bool silent_duplicate_control_ids = false;
    bool warn_instead_of_error_on_invalid_code_page = false;
    std::optional<std::string_view> include_env_value = std::nullopt;
};

struct Dependencies {
    std::vector<std::string> list;

    static Dependencies init();
    void deinit();
};

CompileError compile(
    utils::Io io, std::string_view source, utils::Writer *writer, CompileOptions options);

struct SearchDir {
    utils::Dir dir;
    std::optional<std::string> path;

    void deinit(utils::Io io);
};

struct FontDir {
    struct Font {
        uint16_t id;
        std::array<uint8_t, 148> header_bytes;
    };

    std::vector<Font> fonts;
    std::unordered_map<uint16_t, lex::Token> ids;

    void deinit();
    CompileError add(Font font, lex::Token id_token);
    CompileError writeResData(Compiler *compiler, utils::Writer *writer);
};

struct StringTable {
    struct Block {
        std::vector<lex::Token> strings;
        uint16_t set_indexes = 0;
        res::MemoryFlags memory_flags = res::MemoryFlags::defaults(res::RT::STRING);
        uint32_t characteristics;
        uint32_t version;

        void applyAttributes(
            ast::Node::StringTable *string_table, std::string_view source,
            const ast::CodePageLookup *code_page_lookup);
        CompileError writeResData(
            Compiler *compiler, res::Language language, uint16_t block_id,
            utils::Writer *writer);
    };

    enum class SetError { Ok, StringAlreadyDefined, OutOfMemory };

    std::vector<std::pair<uint16_t, Block>> blocks;

    void deinit();
    SetError set(
        uint16_t id, lex::Token string_token, ast::Node *node,
        std::string_view source, const ast::CodePageLookup *code_page_lookup,
        uint32_t version, uint32_t characteristics);
    std::optional<lex::Token> get(uint16_t id) const;
    CompileError dump() const;
};

struct StringTablesByLanguage {
    std::vector<std::pair<res::Language, StringTable>> tables;

    void deinit();
    StringTable::SetError set(
        res::Language language, uint16_t id, lex::Token string_token, ast::Node *node,
        std::string_view source, const ast::CodePageLookup *code_page_lookup,
        uint32_t version, uint32_t characteristics);
};

enum class OpenSearchPathError {
    Ok,
    FileNotFound,
    NotDir,
    AccessDenied,
    PermissionDenied,
    SymLinkLoop,
    ProcessFdQuotaExceeded,
    SystemFdQuotaExceeded,
    NoDevice,
    SystemResources,
    NetworkNotFound,
    NameTooLong,
    BadPathName,
    Canceled,
    Unexpected,
};

struct Compiler {
    struct State {
        uint16_t icon_id = 1;
        StringTablesByLanguage string_tables = {};
        res::Language language = {};
        FontDir font_dir = {};
        uint32_t version = 0;
        uint32_t characteristics = 0;
    };

    enum class DataType {
        number,
        ascii_string,
        wide_string,
    };

    struct Data {
        DataType tag;
        union {
            literals::Number number;
            std::string ascii_string;
            std::u16string wide_string;
        };

        Data();
        ~Data();
        void deinit();
        utils::Writer::Error write(utils::Writer *writer) const;
    };

    struct FlagsNumber {
        uint32_t value;
        uint32_t not_mask = 0xFFFFFFFF;

        static FlagsNumber evaluateOperator(FlagsNumber lhs, uint8_t operator_char, FlagsNumber rhs);
        uint32_t applyNotMask() const;
    };

    struct FlagsExpressionContext {
        uint32_t initial_value = 0;
        bool initial_value_used = false;
    };

    struct FontStatementValues {
        uint16_t weight = 0;
        bool italic = false;
        ast::Node::FontStatement *node;
    };

    struct ResourceHeaderOptions {
        std::optional<res::Language> language = std::nullopt;
        uint32_t data_size = 0;
    };

    struct ResourceHeader {
        enum class InitError { Ok, OutOfMemory, IdNonAsciiOrdinal, TypeNonAsciiOrdinal };
        enum class CalcSizeError { Ok, Overflow };

        struct SizeInfo {
            uint32_t bytes;
            uint8_t padding_after_name;
        };

        res::NameOrOrdinal name_value;
        res::NameOrOrdinal type_value;
        res::Language language;
        res::MemoryFlags memory_flags;
        uint32_t data_size;
        uint32_t version;
        uint32_t characteristics;
        uint32_t data_version = 0;

        static InitError init(
            literals::SourceBytes id_bytes, literals::SourceBytes type_bytes,
            uint32_t data_size, res::Language language, uint32_t version,
            uint32_t characteristics, ResourceHeader &out);
        void deinit();
        CalcSizeError calcSize(SizeInfo &out) const;
        CompileError writeAssertNoOverflow(utils::Writer *writer) const;
        CompileError write(utils::Writer *writer, errors::DiagnosticsContext err_ctx) const;
        CompileError writeSizeInfo(utils::Writer *writer, SizeInfo size_info) const;
        std::optional<res::RT> predefinedResourceType() const;
        void applyMemoryFlags(const std::vector<lex::Token> &tokens, std::string_view source);
        void applyOptionalStatements(
            const std::vector<ast::Node *> &statements, std::string_view source,
            const ast::CodePageLookup *code_page_lookup);
    };

    std::string_view source;
    utils::Io io;
    utils::Dir cwd;
    State state = {};
    errors::Diagnostics *diagnostics;
    Dependencies *dependencies;
    const ast::CodePageLookup *input_code_pages;
    const ast::CodePageLookup *output_code_pages;
    std::vector<SearchDir> search_dirs;
    bool null_terminate_string_table_strings;
    bool silent_duplicate_control_ids;

    CompileError writeRoot(ast::Node::Root *root, utils::Writer *writer);
    CompileError writeNode(ast::Node *node, utils::Writer *writer);
    CompileError evaluateFilenameExpression(ast::Node *expression_node, std::string &out);
    CompileError parseDlgIncludeString(lex::Token token, std::string &out);
    CompileError writeResourceExternal(ast::Node::ResourceExternal *node, utils::Writer *writer);

    static literals::Number evaluateNumberExpression(
        ast::Node *expression_node, std::string_view source,
        const ast::CodePageLookup *code_page_lookup);

    static uint32_t evaluateFlagsExpressionWithDefault(
        uint32_t default_value, ast::Node *expression_node, std::string_view source,
        const ast::CodePageLookup *code_page_lookup);
    static FlagsNumber evaluateFlagsExpression(
        ast::Node *expression_node, std::string_view source,
        const ast::CodePageLookup *code_page_lookup, FlagsExpressionContext *context);

    CompileError evaluateDataExpression(ast::Node *expression_node, Data &out);
    CompileError writeResourceRawData(ast::Node::ResourceRawData *node, utils::Writer *writer);
    CompileError writeResourceHeader(
        utils::Writer *writer, lex::Token id_token, lex::Token type_token,
        uint32_t data_size, const std::vector<lex::Token> &common_resource_attributes,
        res::Language language);

    static CompileError writeResourceDataNoPadding(
        utils::Writer *writer, utils::Reader *data_reader, uint32_t data_size);
    static CompileError writeResourceData(
        utils::Writer *writer, utils::Reader *data_reader, uint32_t data_size);
    static CompileError writeDataPadding(utils::Writer *writer, uint32_t data_size);
    static uint8_t numPaddingBytesNeeded(uint32_t data_size);

    CompileError evaluateAcceleratorKeyExpression(
        ast::Node *node, bool is_virt, uint16_t &out);
    CompileError writeAccelerators(ast::Node::Accelerators *node, utils::Writer *writer);
    CompileError writeAcceleratorsData(ast::Node::Accelerators *node, utils::Writer *data_writer);
    CompileError writeDialog(ast::Node::Dialog *node, utils::Writer *writer);
    CompileError writeToolbar(ast::Node::Toolbar *node, utils::Writer *writer);
    CompileError writeDialogFont(
        rc::ResourceType resource, FontStatementValues values, utils::Writer *writer);
    CompileError writeMenu(ast::Node::Menu *node, utils::Writer *writer);
    CompileError writeMenuData(
        ast::Node::Menu *node, utils::Writer *data_writer, rc::ResourceType resource);
    CompileError writeMenuItem(
        ast::Node *node, utils::Writer *writer, bool is_last_of_parent);
    CompileError writeVersionInfo(ast::Node::VersionInfo *node, utils::Writer *writer);
    CompileError writeVersionNode(ast::Node *node, utils::Writer *writer);
    CompileError writeStringTable(ast::Node::StringTable *node);
    void writeLanguageStatement(ast::Node::LanguageStatement *node);
    void writeTopLevelSimpleStatement(ast::Node::SimpleStatement *node);

    CompileError resourceHeader(
        lex::Token id_token, lex::Token type_token, ResourceHeaderOptions options,
        ResourceHeader &out);

    static res::Language languageFromLanguageStatement(
        const ast::Node::LanguageStatement *language_statement, std::string_view source,
        const ast::CodePageLookup *code_page_lookup);
    static std::optional<res::Language> getLanguageFromOptionalStatements(
        const std::vector<ast::Node *> &statements, std::string_view source,
        const ast::CodePageLookup *code_page_lookup);
    static CompileError writeEmptyResource(utils::Writer *writer);
    literals::SourceBytes sourceBytesForToken(lex::Token token) const;
    CompileError parseQuotedStringAsWideString(lex::Token token, std::u16string &out);
};

} // namespace compile
} // namespace rc
