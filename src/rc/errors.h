#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "rc/lex.h"
#include "rc/ico.h"
#include "rc/bmp.h"
#include "rc/code_pages.h"
#include "rc/lang.h"
#include "rc/source_mapping.h"
#include "rc/rc.h"
#include "rc/res.h"
#include "rc/utils.h"

namespace rc {
namespace errors {

enum class AllocatorError { Ok, OutOfMemory };
enum class CancelableError { Ok, Canceled };


struct ErrorDetails {
    enum class Type {
        err,
        warning,
        note,
        hint,
    };

    enum class StatementWithU16Param : uint32_t {
        fileversion = 0,
        productversion = 1,
        language = 2,
    };

    struct StringAndLanguage {
        uint16_t id;
        res::Language language;
    };

    struct FileOpenError {
        enum class FileOpenErrorEnum : uint8_t {
            SystemResources,
            AccessDenied,
            PermissionDenied,
            Streaming,
            PipeBusy,
            NoDevice,
            NetworkNotFound,
            AntivirusInterference,
            SymLinkLoop,
            ProcessFdQuotaExceeded,
            SystemFdQuotaExceeded,
            FileNotFound,
            FileTooBig,
            IsDir,
            NoSpaceLeft,
            NotDir,
            PathAlreadyExists,
            ReadOnlyFileSystem,
            DeviceBusy,
            FileLocksUnsupported,
            FileBusy,
            WouldBlock,
            NameTooLong,
            BadPathName,
            Canceled,
            Unexpected,
        };

        using FilenameStringIndex = uint32_t;

        FileOpenErrorEnum err;
        FilenameStringIndex filename_string_index;

        static FileOpenErrorEnum enumFromError(FileOpenErrorEnum err);
    };

    struct IconReadError {
        enum class IconReadErrorEnum : uint8_t {
            OutOfMemory,
            InvalidHeader,
            InvalidImageType,
            ImpossibleDataSize,
            UnexpectedEOF,
            ReadFailed,
        };

        using FilenameStringIndex = uint32_t;

        IconReadErrorEnum err;
        enum class IconType : uint8_t { cursor, icon };
        IconType icon_type;
        FilenameStringIndex filename_string_index;

        static IconReadErrorEnum enumFromError(ico::ReadError err);
    };

    struct IconDirContext {
        enum class IconType : uint8_t { cursor, icon };
        using Padding = uint16_t;

        IconType icon_type;
        ico::ImageFormat icon_format;
        uint16_t index;
        ico::BitmapHeader::Version bitmap_version = ico::BitmapHeader::Version::unknown;
        Padding padding = 0;
    };

    struct BitmapReadError {
        enum class BitmapReadErrorEnum : uint8_t {
            ReadFailed,
            UnexpectedEOF,
            InvalidFileHeader,
            ImpossiblePixelDataOffset,
            UnknownBitmapVersion,
            InvalidBitsPerPixel,
            TooManyColorsInPalette,
            MissingBitfieldMasks,
        };

        using FilenameStringIndex = uint32_t;

        BitmapReadErrorEnum err;
        FilenameStringIndex filename_string_index;

        static BitmapReadErrorEnum enumFromError(bmp::ReadError err);
    };

    struct BitmapUnsupportedDIB {
        using FilenameStringIndex = uint32_t;

        ico::BitmapHeader::Version dib_version;
        FilenameStringIndex filename_string_index;
    };

    struct AcceleratorError {
        enum class AcceleratorErrorEnum : uint8_t {
            EmptyAccelerator,
            AcceleratorTooLong,
            InvalidControlCharacter,
            ControlCharacterOutOfRange,
        };
        using Padding = uint32_t;

        AcceleratorErrorEnum err;
        Padding padding = 0;

        static AcceleratorErrorEnum enumFromError(res::ParseAcceleratorKeyStringError err);
    };

    struct ExpectedTypes {
        bool number = false;
        bool number_expression = false;
        bool string_literal = false;
        bool accelerator_type_or_option = false;
        bool control_class = false;
        bool literal = false;
        uint32_t padding = 0;

        inline static constexpr std::array<std::pair<std::string_view, std::string_view>, 6> strings = {{
            {"number", "number"},
            {"number_expression", "number expression"},
            {"string_literal", "quoted string literal"},
            {"accelerator_type_or_option", "accelerator type or option [ASCII, VIRTKEY, etc]"},
            {"control_class", "control class [BUTTON, EDIT, etc]"},
            {"literal", "unquoted literal"},
        }};

        utils::Writer::Error writeCommaSeparated(utils::Writer *writer) const;
    };

    enum class MenuOrClass : uint8_t { class_, menu };

    union Extra {
        std::monostate none;
        lex::Token::Id expected;
        uint32_t number;
        ExpectedTypes expected_types;
        rc::ResourceType resource;
        StringAndLanguage string_and_language;
        FileOpenError file_open_error;
        IconReadError icon_read_error;
        IconDirContext icon_dir;
        BitmapReadError bmp_read_error;
        AcceleratorError accelerator_error;
        StatementWithU16Param statement_with_u16_param;
        MenuOrClass menu_or_class;
    };

    enum class Error {
        unfinished_string_literal,
        string_literal_too_long,
        invalid_number_with_exponent,
        invalid_digit_character_in_number_literal,
        illegal_byte,
        illegal_byte_outside_string_literals,
        illegal_codepoint_outside_string_literals,
        illegal_byte_order_mark,
        illegal_private_use_character,
        found_c_style_escaped_quote,
        code_page_pragma_missing_left_paren,
        code_page_pragma_missing_right_paren,
        code_page_pragma_invalid_code_page,
        code_page_pragma_not_integer,
        code_page_pragma_overflow,
        code_page_pragma_unsupported_code_page,
        unfinished_raw_data_block,
        unfinished_string_table_block,
        expected_token,
        expected_something_else,
        resource_type_cant_use_raw_data,
        id_must_be_ordinal,
        name_or_id_not_allowed,
        string_resource_as_numeric_type,
        ascii_character_not_equivalent_to_virtual_key_code,
        empty_menu_not_allowed,
        rc_would_miscompile_version_value_padding,
        rc_would_miscompile_version_value_byte_count,
        code_page_pragma_in_included_file,
        nested_resource_level_exceeds_max,
        too_many_dialog_controls_or_toolbar_buttons,
        nested_expression_level_exceeds_max,
        close_paren_expression,
        unary_plus_expression,
        rc_could_miscompile_control_params,
        dangling_literal_at_eof,
        disjoint_code_page,
        string_already_defined,
        font_id_already_defined,
        file_open_error,
        invalid_accelerator_key,
        accelerator_type_required,
        accelerator_shift_or_control_without_virtkey,
        rc_would_miscompile_control_padding,
        rc_would_miscompile_control_class_ordinal,
        rc_would_error_on_icon_dir,
        format_not_supported_in_icon_dir,
        icon_dir_and_resource_type_mismatch,
        icon_read_error,
        rc_would_error_on_bitmap_version,
        max_icon_ids_exhausted,
        bmp_read_error,
        bmp_ignored_palette_bytes,
        bmp_missing_palette_bytes,
        rc_would_miscompile_bmp_palette_padding,
        resource_header_size_exceeds_max,
        resource_data_size_exceeds_max,
        control_extra_data_size_exceeds_max,
        version_node_size_exceeds_max,
        fontdir_size_exceeds_max,
        number_expression_as_filename,
        control_id_already_defined,
        invalid_filename,
        rc_would_error_u16_with_l_suffix,
        result_contains_fontdir,
        rc_would_miscompile_dialog_menu_id,
        rc_would_miscompile_dialog_class,
        rc_would_miscompile_dialog_menu_or_class_id_forced_ordinal,
        rc_would_miscompile_dialog_menu_id_starts_with_digit,
        dialog_menu_id_was_uppercased,
        duplicate_optional_statement_skipped,
        invalid_digit_character_in_ordinal,
        rc_would_miscompile_codepoint_whitespace,
        rc_would_miscompile_codepoint_skip,
        rc_would_miscompile_codepoint_bom,
        tab_converted_to_spaces,
        win32_non_ascii_ordinal,
        failed_to_open_cwd,
    };

    Error err;
    lex::Token token;
    code_pages::SupportedCodePage code_page;
    std::optional<lex::Token> token_span_start = std::nullopt;
    std::optional<lex::Token> token_span_end = std::nullopt;
    Type type = Type::err;
    bool print_source_line = true;
    Extra extra = {};

    utils::Writer::Error render(
        utils::Writer *writer, std::string_view source,
        const std::vector<std::string_view> &strings) const;

    struct VisualTokenInfo {
        size_t before_len;
        size_t point_offset;
        size_t after_len;
    };

    VisualTokenInfo visualTokenInfo(
        size_t source_line_start, size_t source_line_end,
        std::string_view source) const;
};

struct ErrorDetailsWithoutCodePage {
    ErrorDetails::Error err;
    lex::Token token;
    std::optional<lex::Token> token_span_start = std::nullopt;
    std::optional<lex::Token> token_span_end = std::nullopt;
    ErrorDetails::Type type = ErrorDetails::Type::err;
    bool print_source_line = true;
    ErrorDetails::Extra extra = {};
};

struct Diagnostics {
    std::vector<ErrorDetails> errors;
    std::vector<std::string> strings;

    using SmallestStringIndexType = uint32_t;

    static Diagnostics init();
    void deinit();
    AllocatorError append(ErrorDetails error_details);
    AllocatorError putString(std::string_view str, SmallestStringIndexType &out);
    CancelableError renderToStderr(
        utils::Io io, utils::Dir cwd, std::string_view source,
        source_mapping::SourceMappings *source_mappings);
    bool contains(ErrorDetails::Error err) const;
    bool containsAny(const std::vector<ErrorDetails::Error> &errors) const;
};

struct DiagnosticsContext {
    Diagnostics *diagnostics;
    lex::Token token;
    code_pages::SupportedCodePage code_page;
};

enum class RenderErrorMessageError { Ok, Canceled, Unexpected, WriteFailed };

RenderErrorMessageError renderErrorMessage(
    utils::Io io, utils::Terminal t, utils::Dir cwd,
    ErrorDetails err_details, std::string_view source,
    const std::vector<std::string_view> &strings,
    source_mapping::SourceMappings *source_mappings);

} // namespace errors
} // namespace rc
