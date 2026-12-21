#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>

#include "rc/utils.h"

namespace rc {
namespace source_mapping {

enum class PutError { Ok, OutOfMemory };
enum class SetError { Ok, OutOfMemory };
enum class CollapseError { Ok, OutOfMemory };

/// Same thing as StringTable in Zig's src/Wasm.zig
struct StringTable {
    std::string data;
    std::unordered_map<std::string, uint32_t> map;

    void deinit();

    PutError put(std::string_view value, uint32_t &out);

    std::string_view get(uint32_t offset) const;

    std::optional<uint32_t> getOffset(std::string_view value) const;
};

struct SourceMappings {
    struct Source {
        size_t start_line;
        size_t span = 0;
        size_t corresponding_start_line;
        uint32_t filename_offset;
    };
    using Sources = std::map<size_t, Source>;

    Sources sources;
    StringTable files;
    /// The default assumes that the first filename added is the root file.
    /// The value should be set to the correct offset if that assumption does not hold.
    uint32_t root_filename_offset = 0;
    size_t end_line = 0;

    void deinit();

    /// Find the node that 'contains' the `line`, i.e. the node's start_line is
    /// >= `line`
    Source *findNode(size_t line);
    const Source *findNode(size_t line) const;

    /// Note: `line_num` and `corresponding_line_num` start at 1
    SetError set(size_t line_num, size_t corresponding_line_num, uint32_t filename_offset);

    /// Note: `line_num` starts at 1
    std::optional<Source> get(size_t line_num) const;

    struct CorrespondingSpan {
        size_t start_line;
        size_t end_line;
        uint32_t filename_offset;
    };

    std::optional<CorrespondingSpan> getCorrespondingSpan(size_t line_num) const;

    CollapseError collapse(size_t line_num, size_t num_following_lines_to_collapse);

    /// Returns true if the line is from the main/root file (i.e. not a file that has been
    /// `#include`d).
    bool isRootFile(size_t line_num) const;
};

struct ParseLineCommandsResult {
    std::string result;
    SourceMappings mappings;
};

struct CurrentMapping {
    size_t line_num = 1;
    std::string filename;
    bool pending = true;
    bool ignore_contents = false;
};

struct ParseAndRemoveLineCommandsOptions {
    std::optional<std::string_view> initial_filename = std::nullopt;
};

enum class ParseAndRemoveLineCommandsError { Ok, OutOfMemory, InvalidLineCommand, LineNumberOverflow };

/// Parses and removes #line commands as well as all source code that is within a file
/// with .c or .h extensions.
///
/// > RC treats files with the .c and .h extensions in a special manner. It
/// > assumes that a file with one of these extensions does not contain
/// > resources. If a file has the .c or .h file name extension, RC ignores all
/// > lines in the file except the preprocessor directives. Therefore, to
/// > include a file that contains resources in another resource script, give
/// > the file to be included an extension other than .c or .h.
/// from https://learn.microsoft.com/en-us/windows/win32/menurc/preprocessor-directives
///
/// Returns a slice of `buf` with the aforementioned stuff removed as well as a mapping
/// between the lines and their corresponding lines in their original files.
///
/// `buf` must be at least as long as `source`
/// In-place transformation is supported (i.e. `source` and `buf` can be the same slice)
///
/// If `options.initial_filename` is provided, that filename is guaranteed to be
/// within the `mappings.files` table and `root_filename_offset` will be set appropriately.
ParseAndRemoveLineCommandsError parseAndRemoveLineCommands(
    std::string_view source, uint8_t *buf, size_t buf_len,
    ParseAndRemoveLineCommandsOptions options, ParseLineCommandsResult &out);

/// Note: This should function the same as lex.LineHandler.currentIndexFormsLineEndingPair
bool formsLineEndingPair(std::string_view source, uint8_t line_ending, size_t next_index);

enum class HandleLineEndError { Ok, OutOfMemory, LineNumberOverflow };
HandleLineEndError handleLineEnd(
    size_t post_processed_line_number, SourceMappings *mapping, CurrentMapping *current_mapping);

enum class HandleLineCommandError { Ok, OutOfMemory, InvalidLineCommand };
// TODO: Might want to provide diagnostics on invalid line commands instead of just returning
HandleLineCommandError handleLineCommand(std::string_view line_command, CurrentMapping *current_mapping);

ParseAndRemoveLineCommandsError parseAndRemoveLineCommandsAlloc(
    std::string_view source, ParseAndRemoveLineCommandsOptions options, ParseLineCommandsResult &out);

enum class ParseFilenameError { Ok, OutOfMemory, InvalidString };
/// C-style string parsing with a few caveats:
/// - The str cannot contain newlines or carriage returns
/// - Hex and octal escape are limited to u8
/// - No handling/support for L, u, or U prefixed strings
/// - The start and end double quotes should be omitted from the `str`
/// - Other than the above, does not assume any validity of the strings (i.e. there
///   may be unescaped double quotes within the str) and will return error.InvalidString
///   on any problems found.
///
/// The result is a UTF-8 encoded string.
ParseFilenameError parseFilename(std::string_view str, std::string &out);

} // namespace source_mapping
} // namespace rc
