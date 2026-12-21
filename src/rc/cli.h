#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>

#include "rc/code_pages.h"
#include "rc/cvtres.h"
#include "rc/lex.h"
#include "rc/utils.h"

namespace rc {
namespace cli {

constexpr uint32_t max_string_literal_length_100_percent = 8192;

inline constexpr std::string_view usage_string_after_command_name = R"USAGE( [options] [--] <INPUT> [<OUTPUT>]

The sequence -- can be used to signify when to stop parsing options.
This avoids ambiguity when the input path begins with a forward slash.

Supported option prefixes are /, -, and --, so e.g. /h, -h, and --h all work.
Drop-in compatible with the Microsoft Resource Compiler.

Supported Win32 RC Options:
  /?, /h                  Print this help and exit.
  /v                      Verbose (print progress messages).
  /d <name>[=<value>]     Define a symbol (during preprocessing).
  /u <name>               Undefine a symbol (during preprocessing).
  /fo <value>             Specify output file path.
  /l <value>              Set default language using hexadecimal id (ex: 409).
  /ln <value>             Set default language using language name (ex: en-us).
  /i <value>              Add an include path.
  /x                      Ignore INCLUDE environment variable.
  /c <value>              Set default code page (ex: 65001).
  /w                      Warn on invalid code page in .rc (instead of error).
  /y                      Suppress warnings for duplicate control IDs.
  /n                      Null-terminate all strings in string tables.
  /sl <value>             Specify string literal length limit in percentage (1-100)
                          where 100 corresponds to a limit of 8192. If the /sl
                          option is not specified, the default limit is 4097.
  /p                      Only run the preprocessor and output a .rcpp file.

No-op Win32 RC Options:
  /nologo, /a, /r         Options that are recognized but do nothing.

Unsupported Win32 RC Options:
  /fm, /q, /g, /gn, /g1, /g2     Unsupported MUI-related options.
  /?c, /hc, /t, /tp:<prefix>,    Unsupported LCX/LCE-related options.
     /tn, /tm, /tc, /tw, /te,
                    /ti, /ta
  /z                             Unsupported font-substitution-related option.
  /s                             Unsupported HWB-related option.

Custom Options (resinator-specific):
  /:no-preprocess           Do not run the preprocessor.
  /:debug                   Output the preprocessed .rc file and the parsed AST.
  /:auto-includes <value>   Set the automatic include path detection behavior.
    any                     (default) Use MSVC if available, fall back to MinGW
    msvc                    Use MSVC include paths (must be present on the system)
    gnu                     Use MinGW include paths
    none                    Do not use any autodetected include paths
  /:depfile <path>          Output a file containing a list of all the files that
                            the .rc includes or otherwise depends on.
  /:depfile-fmt <value>     Output format of the depfile, if /:depfile is set.
    json                    (default) A top-level JSON array of paths
  /:input-format <value>    If not specified, the input format is inferred.
    rc                      (default if input format cannot be inferred)
    res                     Compiled .rc file, implies /:output-format coff
    rcpp                    Preprocessed .rc file, implies /:no-preprocess
  /:output-format <value>   If not specified, the output format is inferred.
    res                     (default if output format cannot be inferred)
    coff                    COFF object file (extension: .obj or .o)
    rcpp                    Preprocessed .rc file, implies /p
  /:target <arch>           Set the target machine for COFF object files.
                            Can be specified either as PE/COFF machine constant
                            name (X64, ARM64, etc) or Zig/LLVM CPU name (x86_64,
                            aarch64, etc). The default is X64 (aka x86_64).
                            Also accepts a full Zig/LLVM triple, but everything
                            except the architecture is ignored.

Note: For compatibility reasons, all custom options start with :
)USAGE";

utils::Writer::Error writeUsage(utils::Writer *writer, std::string_view command_name);

enum class AllocatorError { Ok, OutOfMemory };
enum class CancelableError { Ok, Canceled };

struct Diagnostics {
    struct ErrorDetails {
        struct ArgSpan {
            bool point_at_next_arg = false;
            size_t name_offset = 0;
            size_t prefix_len = 0;
            size_t value_offset = 0;
            size_t name_len = 0;
        };

        enum class Type { err, warning, note };

        size_t arg_index;
        ArgSpan arg_span = {};
        std::string msg;
        Type type = Type::err;
        bool print_args = true;
    };

    std::vector<ErrorDetails> errors;

    static Diagnostics init();
    void deinit();
    AllocatorError append(ErrorDetails error_details);
    CancelableError renderToStderr(
        utils::Io io, const std::vector<std::string_view> &args);
    utils::Writer::Error renderToTerminal(
        utils::Terminal terminal, const std::vector<std::string_view> &args);
    utils::Writer::Error renderToWriter(
        utils::Writer *writer, const std::vector<std::string_view> &args);
    bool hasError() const;
};

struct Options {
    struct IoSource {
        enum class Tag { stdio, filename };
        Tag tag;
        union {
            utils::File stdio;
            std::string filename;
        };

        IoSource() : tag(Tag::filename), filename() {}
        ~IoSource();
    };
    enum class AutoIncludes { any, msvc, gnu, none };
    enum class DepfileFormat { json };
    enum class InputFormat { rc, res, rcpp };
    enum class OutputFormat {
        res,
        coff,
        rcpp,
    };
    enum class Preprocess { no, yes, only };
    enum class SymbolAction { define, undefine };
    struct SymbolValue {
        SymbolAction tag;
        union {
            std::string define;
            std::monostate undefine;
        };

        SymbolValue() : tag(SymbolAction::undefine), undefine() {}
        ~SymbolValue();
        void deinit();
    };

    IoSource input_source;
    IoSource output_source;
    std::vector<std::string> extra_include_paths;
    bool ignore_include_env_var = false;
    Preprocess preprocess = Preprocess::yes;
    std::optional<uint16_t> default_language_id = std::nullopt;
    std::optional<code_pages::SupportedCodePage> default_code_page = std::nullopt;
    bool verbose = false;
    std::unordered_map<std::string, SymbolValue> symbols;
    bool null_terminate_string_table_strings = false;
    uint16_t max_string_literal_codepoints = lex::default_max_string_literal_codepoints;
    bool silent_duplicate_control_ids = false;
    bool warn_instead_of_error_on_invalid_code_page = false;
    bool debug = false;
    bool print_help_and_exit = false;
    AutoIncludes auto_includes = AutoIncludes::any;
    std::optional<std::string> depfile_path = std::nullopt;
    DepfileFormat depfile_fmt = DepfileFormat::json;
    InputFormat input_format = InputFormat::rc;
    OutputFormat output_format = OutputFormat::res;
    cvtres::CoffOptions coff_options = {};

    AllocatorError define(std::string_view identifier, std::string_view value);
    AllocatorError undefine(std::string_view identifier);
    AllocatorError maybeAppendRC(utils::Io io, utils::Dir cwd);
    void deinit();
    utils::Writer::Error dumpVerbose(utils::Writer *writer) const;
};

std::string_view extension(Options::OutputFormat format);

struct Arg {
    enum class Prefix : uint8_t { long_, short_, slash };
    enum class ValueError { Ok, MissingValue };

    struct Value {
        std::string_view slice;
        uint8_t index_increment = 1;

        Diagnostics::ErrorDetails::ArgSpan argSpan(Arg arg) const;
        size_t index(size_t arg_index) const;
    };

    struct Context;

    Prefix prefix;
    size_t name_offset;
    std::string_view full;

    static bool fromString(std::string_view str, Arg &out);
    std::string_view prefixSlice() const;
    std::string_view name() const;
    std::string_view optionWithoutPrefix(size_t option_len) const;
    Diagnostics::ErrorDetails::ArgSpan missingSpan() const;
    Diagnostics::ErrorDetails::ArgSpan optionAndAfterSpan() const;
    Diagnostics::ErrorDetails::ArgSpan optionSpan(size_t option_len) const;
    bool looksLikeFilepath(utils::Io io) const;
    ValueError value(
        size_t option_len, size_t index,
        const std::vector<std::string_view> &args, Value &out) const;
};

struct Arg::Context {
    size_t index;
    size_t option_len;
    Arg arg;
    Arg::Value value;
};

enum class ParseError { Ok, ParseError, OutOfMemory };

ParseError parse(
    utils::Io io, const std::vector<std::string_view> &args,
    Diagnostics *diagnostics, Options &out);

AllocatorError filepathWithExtension(
    std::string_view path, std::string_view ext, std::string &out);

bool isSupportedInputExtension(std::string_view ext);
bool isSupportedTransformation(Options::InputFormat input, Options::OutputFormat output);
bool isValidIdentifier(std::string_view str);

enum class ParsePercentError { Ok, InvalidFormat };
ParsePercentError parsePercent(std::string_view str, uint32_t &out);

utils::Writer::Error renderErrorMessage(
    utils::Terminal t, Diagnostics::ErrorDetails err_details,
    const std::vector<std::string_view> &args);

} // namespace cli
} // namespace rc
