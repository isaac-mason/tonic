#include "test.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <unistd.h>

#include "rc/cli.h"

using rc::cli::AllocatorError;
using rc::cli::Diagnostics;
using rc::cli::Options;
using rc::cli::ParseError;
using rc::cli::parse;

namespace {

std::string lines(std::initializer_list<const char *> ls) {
    std::string out;
    bool first = true;
    for (const char *l : ls) {
        if (!first) out += '\n';
        out += l;
        first = false;
    }
    return out;
}

std::string renderDiagnostics(Diagnostics &diagnostics, const std::vector<std::string_view> &args) {
    std::vector<char> buf(1 << 16);
    rc::utils::Writer writer = rc::utils::Writer::fixed(reinterpret_cast<uint8_t *>(buf.data()), buf.size());
    (void)diagnostics.renderToWriter(&writer, args);
    return std::string(reinterpret_cast<const char *>(buf.data()), writer.pos);
}

void expectParseError(std::initializer_list<std::string_view> args_list, std::string expected_output) {
    std::vector<std::string_view> args(args_list.begin(), args_list.end());
    Diagnostics diagnostics = Diagnostics::init();
    Options options;
    ParseError err = parse(rc::utils::Io{}, args, &diagnostics, options);
    EXPECT_EQ(ParseError::ParseError, err);
    std::string out = renderDiagnostics(diagnostics, args);
    EXPECT_EQ(expected_output, out);
    diagnostics.deinit();
    options.deinit();
}

void expectParse(std::initializer_list<std::string_view> args_list, Options &options) {
    std::vector<std::string_view> args(args_list.begin(), args_list.end());
    Diagnostics diagnostics = Diagnostics::init();
    ParseError err = parse(rc::utils::Io{}, args, &diagnostics, options);
    EXPECT_EQ(ParseError::Ok, err);
    std::string out = renderDiagnostics(diagnostics, args);
    EXPECT_EQ(std::string(""), out);
    diagnostics.deinit();
}

void expectParseWarning(
    std::initializer_list<std::string_view> args_list, std::string expected_output, Options &options) {
    std::vector<std::string_view> args(args_list.begin(), args_list.end());
    Diagnostics diagnostics = Diagnostics::init();
    ParseError err = parse(rc::utils::Io{}, args, &diagnostics, options);
    EXPECT_EQ(ParseError::Ok, err);
    std::string out = renderDiagnostics(diagnostics, args);
    EXPECT_EQ(expected_output, out);
    diagnostics.deinit();
}

std::string_view inputFilename(const Options &options) {
    return std::string_view(options.input_source.filename);
}

std::string_view outputFilename(const Options &options) {
    return std::string_view(options.output_source.filename);
}

} // namespace

TEST("parsePercent") {
    uint32_t result = 0;
    EXPECT_EQ(rc::cli::ParsePercentError::Ok, rc::cli::parsePercent("16", result));
    EXPECT_EQ(uint32_t(16), result);
    EXPECT_EQ(rc::cli::ParsePercentError::Ok, rc::cli::parsePercent("0x1A", result));
    EXPECT_EQ(uint32_t(0), result);
    EXPECT_EQ(rc::cli::ParsePercentError::Ok, rc::cli::parsePercent("1zzzz", result));
    EXPECT_EQ(uint32_t(0x1), result);
    EXPECT_EQ(rc::cli::ParsePercentError::Ok, rc::cli::parsePercent("-1", result));
    EXPECT_EQ(uint32_t(0xffffffff), result);
    EXPECT_EQ(rc::cli::ParsePercentError::Ok, rc::cli::parsePercent("-16", result));
    EXPECT_EQ(uint32_t(0xfffffff0), result);
    EXPECT_EQ(rc::cli::ParsePercentError::Ok, rc::cli::parsePercent("4294967297", result));
    EXPECT_EQ(uint32_t(1), result);
    EXPECT_EQ(rc::cli::ParsePercentError::InvalidFormat, rc::cli::parsePercent("--1", result));
    EXPECT_EQ(rc::cli::ParsePercentError::InvalidFormat, rc::cli::parsePercent("ha", result));
    EXPECT_EQ(rc::cli::ParsePercentError::InvalidFormat, rc::cli::parsePercent("\xC2\xB9", result));
    EXPECT_EQ(rc::cli::ParsePercentError::InvalidFormat, rc::cli::parsePercent("~1", result));
}

TEST("parse errors: basic") {
    expectParseError({"/"}, lines({
        "<cli>: error: invalid option: /", " ... /", "     ^", "<cli>: error: missing input filename", "", ""
    }));
    expectParseError({"/ln"}, lines({
        "<cli>: error: missing language tag after /ln option", " ... /ln", "     ~~~~^", "<cli>: error: missing input filename", "", ""
    }));
    expectParseError({"-vln"}, lines({
        "<cli>: error: missing language tag after -ln option", " ... -vln", "     ~ ~~~^", "<cli>: error: missing input filename", "", ""
    }));
    expectParseError({"/_not-an-option"}, lines({
        "<cli>: error: invalid option: /_not-an-option", " ... /_not-an-option", "     ~^~~~~~~~~~~~~~", "<cli>: error: missing input filename", "", ""
    }));
    expectParseError({"-_not-an-option"}, lines({
        "<cli>: error: invalid option: -_not-an-option", " ... -_not-an-option", "     ~^~~~~~~~~~~~~~", "<cli>: error: missing input filename", "", ""
    }));
    expectParseError({"--_not-an-option"}, lines({
        "<cli>: error: invalid option: --_not-an-option", " ... --_not-an-option", "     ~~^~~~~~~~~~~~~~", "<cli>: error: missing input filename", "", ""
    }));
    expectParseError({"/v_not-an-option"}, lines({
        "<cli>: error: invalid option: /_not-an-option", " ... /v_not-an-option", "     ~ ^~~~~~~~~~~~~~", "<cli>: error: missing input filename", "", ""
    }));
    expectParseError({"-v_not-an-option"}, lines({
        "<cli>: error: invalid option: -_not-an-option", " ... -v_not-an-option", "     ~ ^~~~~~~~~~~~~~", "<cli>: error: missing input filename", "", ""
    }));
    expectParseError({"--v_not-an-option"}, lines({
        "<cli>: error: invalid option: --_not-an-option", " ... --v_not-an-option", "     ~~ ^~~~~~~~~~~~~~", "<cli>: error: missing input filename", "", ""
    }));
}

TEST("inferred absolute filepaths") {
    {
        Options options;
        expectParseWarning({"/fo", "foo.res", "/home/absolute/path.rc"}, lines({
            "<cli>: note: this argument was inferred to be a filepath, so argument parsing was terminated", " ... /home/absolute/path.rc", "     ^~~~~~~~~~~~~~~~~~~~~~", ""
        }), options);
        options.deinit();
    }
    {
        Options options;
        expectParseWarning({"/home/absolute/path.rc", "foo.res"}, lines({
            "<cli>: note: this argument was inferred to be a filepath, so argument parsing was terminated", " ... /home/absolute/path.rc ...", "     ^~~~~~~~~~~~~~~~~~~~~~", ""
        }), options);
        options.deinit();
    }
    {
        Options options;
        expectParse({"/home/absolute/path.rc", "foo.rc", "foo.res"}, options);
        EXPECT_EQ(true, options.print_help_and_exit);
        options.deinit();
    }
    {
        Options options;
        expectParse({"/xvFO/some/absolute/path.res", "foo.rc"}, options);
        EXPECT_EQ(true, options.verbose);
        EXPECT_EQ(true, options.ignore_include_env_var);
        EXPECT_EQ(std::string_view("foo.rc"), inputFilename(options));
        EXPECT_EQ(std::string_view("/some/absolute/path.res"), outputFilename(options));
        options.deinit();
    }
}

TEST("parse errors: /ln") {
    expectParseError({"/ln", "invalid", "foo.rc"}, lines({
        "<cli>: error: invalid language tag: invalid", " ... /ln invalid ...", "     ~~~~^~~~~~~", ""
    }));
    expectParseError({"/lninvalid", "foo.rc"}, lines({
        "<cli>: error: invalid language tag: invalid", " ... /lninvalid ...", "     ~~~^~~~~~~", ""
    }));
}

TEST("parse: options") {
    {
        Options options;
        expectParse({"/v", "foo.rc"}, options);
        EXPECT_EQ(true, options.verbose);
        EXPECT_EQ(std::string_view("foo.rc"), inputFilename(options));
        EXPECT_EQ(std::string_view("foo.res"), outputFilename(options));
        options.deinit();
    }
    {
        Options options;
        expectParse({"/vx", "foo.rc"}, options);
        EXPECT_EQ(true, options.verbose);
        EXPECT_EQ(true, options.ignore_include_env_var);
        EXPECT_EQ(std::string_view("foo.rc"), inputFilename(options));
        EXPECT_EQ(std::string_view("foo.res"), outputFilename(options));
        options.deinit();
    }
    {
        Options options;
        expectParse({"/xv", "foo.rc"}, options);
        EXPECT_EQ(true, options.verbose);
        EXPECT_EQ(true, options.ignore_include_env_var);
        EXPECT_EQ(std::string_view("foo.rc"), inputFilename(options));
        EXPECT_EQ(std::string_view("foo.res"), outputFilename(options));
        options.deinit();
    }
    {
        Options options;
        expectParse({"/xvFObar.res", "foo.rc"}, options);
        EXPECT_EQ(true, options.verbose);
        EXPECT_EQ(true, options.ignore_include_env_var);
        EXPECT_EQ(std::string_view("foo.rc"), inputFilename(options));
        EXPECT_EQ(std::string_view("bar.res"), outputFilename(options));
        options.deinit();
    }
}

TEST("parse: define and undefine") {
    {
        Options options;
        expectParse({"/dfoo", "foo.rc"}, options);
        auto it = options.symbols.find("foo");
        EXPECT_EQ(true, it != options.symbols.end());
        if (it != options.symbols.end()) {
            EXPECT_EQ(Options::SymbolAction::define, it->second.tag);
            EXPECT_EQ(std::string_view("1"), std::string_view(it->second.define));
        }
        options.deinit();
    }
    {
        Options options;
        expectParse({"/dfoo=bar", "/dfoo=baz", "foo.rc"}, options);
        auto it = options.symbols.find("foo");
        EXPECT_EQ(true, it != options.symbols.end());
        if (it != options.symbols.end()) {
            EXPECT_EQ(Options::SymbolAction::define, it->second.tag);
            EXPECT_EQ(std::string_view("baz"), std::string_view(it->second.define));
        }
        options.deinit();
    }
    {
        Options options;
        expectParse({"/ufoo", "foo.rc"}, options);
        auto it = options.symbols.find("foo");
        EXPECT_EQ(true, it != options.symbols.end());
        if (it != options.symbols.end()) {
            EXPECT_EQ(Options::SymbolAction::undefine, it->second.tag);
        }
        options.deinit();
    }
    {
        Options options;
        expectParse({"/ufoo", "/dfoo", "foo.rc"}, options);
        auto it = options.symbols.find("foo");
        EXPECT_EQ(true, it != options.symbols.end());
        if (it != options.symbols.end()) {
            EXPECT_EQ(Options::SymbolAction::undefine, it->second.tag);
        }
        options.deinit();
    }
    {
        Options options;
        expectParse({"/dfoo", "/ufoo", "/dfoo", "foo.rc"}, options);
        auto it = options.symbols.find("foo");
        EXPECT_EQ(true, it != options.symbols.end());
        if (it != options.symbols.end()) {
            EXPECT_EQ(Options::SymbolAction::undefine, it->second.tag);
        }
        options.deinit();
    }
    {
        Options options;
        expectParseWarning({"/dfoo bar", "/u", "0leadingdigit", "foo.rc"}, lines({
            "<cli>: warning: symbol \"foo bar\" is not a valid identifier and therefore cannot be defined",
            " ... /dfoo bar ...",
            "     ~~^~~~~~~",
            "<cli>: warning: symbol \"0leadingdigit\" is not a valid identifier and therefore cannot be undefined",
            " ... /u 0leadingdigit ...",
            "     ~~~^~~~~~~~~~~~~",
            "",
        }), options);
        EXPECT_EQ(size_t(0), options.symbols.size());
        options.deinit();
    }
}

TEST("parse: /sl") {
    expectParseError({"/sl", "0", "foo.rc"}, lines({
        "<cli>: error: percent out of range: 0 (parsed from '0')",
        " ... /sl 0 ...",
        "     ~~~~^",
        "<cli>: note: string length percent must be an integer between 1 and 100 (inclusive)",
        "",
        "",
    }));
    expectParseError({"/sl", "abcd", "foo.rc"}, lines({
        "<cli>: error: invalid percent format 'abcd'",
        " ... /sl abcd ...",
        "     ~~~~^~~~",
        "<cli>: note: string length percent must be an integer between 1 and 100 (inclusive)",
        "",
        "",
    }));
    {
        Options options;
        expectParse({"foo.rc"}, options);
        EXPECT_EQ(uint16_t(rc::lex::default_max_string_literal_codepoints), options.max_string_literal_codepoints);
        options.deinit();
    }
    {
        Options options;
        expectParse({"/sl100", "foo.rc"}, options);
        EXPECT_EQ(uint16_t(rc::cli::max_string_literal_length_100_percent), options.max_string_literal_codepoints);
        options.deinit();
    }
    {
        Options options;
        expectParse({"-SL33", "foo.rc"}, options);
        EXPECT_EQ(uint16_t(2703), options.max_string_literal_codepoints);
        options.deinit();
    }
    {
        Options options;
        expectParse({"/sl15", "foo.rc"}, options);
        EXPECT_EQ(uint16_t(1228), options.max_string_literal_codepoints);
        options.deinit();
    }
}

TEST("parse: unsupported MUI-related options") {
    expectParseError({"/q", "blah", "/g1", "-G2", "blah", "/fm", "blah", "/g", "blah", "foo.rc"}, lines({
        "<cli>: error: the /q option is unsupported", " ... /q ...", "     ~^",
        "<cli>: error: the /g1 option is unsupported", " ... /g1 ...", "     ~^~",
        "<cli>: error: the -G2 option is unsupported", " ... -G2 ...", "     ~^~",
        "<cli>: error: the /fm option is unsupported", " ... /fm ...", "     ~^~",
        "<cli>: error: the /g option is unsupported", " ... /g ...", "     ~^",
        "",
    }));
}

TEST("parse: unsupported LCX/LCE-related options") {
    expectParseError({"/t", "/tp:", "/tp:blah", "/tm", "/tc", "/tw", "-TEti", "/ta", "/tn", "blah", "foo.rc"}, lines({
        "<cli>: error: the /t option is unsupported", " ... /t ...", "     ~^",
        "<cli>: error: missing value for /tp: option", " ... /tp:  ...", "     ~~~~^",
        "<cli>: error: the /tp: option is unsupported", " ... /tp: ...", "     ~^~~",
        "<cli>: error: the /tp: option is unsupported", " ... /tp:blah ...", "     ~^~~~~~~",
        "<cli>: error: the /tm option is unsupported", " ... /tm ...", "     ~^~",
        "<cli>: error: the /tc option is unsupported", " ... /tc ...", "     ~^~",
        "<cli>: error: the /tw option is unsupported", " ... /tw ...", "     ~^~",
        "<cli>: error: the -TE option is unsupported", " ... -TEti ...", "     ~^~",
        "<cli>: error: the -ti option is unsupported", " ... -TEti ...", "     ~  ^~",
        "<cli>: error: the /ta option is unsupported", " ... /ta ...", "     ~^~",
        "<cli>: error: the /tn option is unsupported", " ... /tn ...", "     ~^~",
        "",
    }));
}

TEST("parse: output filename specified twice") {
    expectParseError({"/fo", "foo.res", "foo.rc", "foo.res"}, lines({
        "<cli>: error: output filename already specified",
        " ... foo.res",
        "     ^~~~~~~",
        "<cli>: note: output filename previously specified here",
        " ... /fo foo.res ...",
        "     ~~~~^~~~~~~",
        "",
    }));
}

TEST("parse: input and output formats") {
    {
        expectParseError({"/:output-format", "rcpp", "foo.res"}, lines({
            "<cli>: error: input format 'res' cannot be converted to output format 'rcpp'",
            "",
            "<cli>: note: the input format was inferred from the input filename",
            " ... foo.res",
            "     ^~~~~~~",
            "<cli>: note: the output format was specified here",
            " ... /:output-format rcpp ...",
            "     ~~~~~~~~~~~~~~~~^~~~",
            "",
        }));
    }
    {
        expectParseError({"foo.res", "foo.rcpp"}, lines({
            "<cli>: error: input format 'res' cannot be converted to output format 'rcpp'",
            "",
            "<cli>: note: the input format was inferred from the input filename",
            " ... foo.res ...",
            "     ^~~~~~~",
            "<cli>: note: the output format was inferred from the output filename",
            " ... foo.rcpp",
            "     ^~~~~~~~",
            "",
        }));
    }
    {
        expectParseError({"/:input-format", "res", "foo"}, lines({
            "<cli>: error: input format 'res' cannot be converted to output format 'res'",
            "",
            "<cli>: note: the input format was specified here",
            " ... /:input-format res ...",
            "     ~~~~~~~~~~~~~~~^~~",
            "<cli>: note: the output format was unable to be inferred from the input filename, so the default was used",
            " ... foo",
            "     ^~~",
            "",
        }));
    }
    {
        expectParseError({"/p", "/:input-format", "res", "foo"}, lines({
            "<cli>: error: input format 'res' cannot be converted to output format 'res'",
            "",
            "<cli>: error: the /p option cannot be used with output format 'res'",
            " ... /p ...",
            "     ^~",
            "<cli>: note: the input format was specified here",
            " ... /:input-format res ...",
            "     ~~~~~~~~~~~~~~~^~~",
            "<cli>: note: the output format was unable to be inferred from the input filename, so the default was used",
            " ... foo",
            "     ^~~",
            "",
        }));
    }
    {
        expectParseError({"/:output-format", "coff", "/p", "foo.rc"}, lines({
            "<cli>: error: the /p option cannot be used with output format 'coff'",
            " ... /p ...",
            "     ^~",
            "<cli>: note: the output format was specified here",
            " ... /:output-format coff ...",
            "     ~~~~~~~~~~~~~~~~^~~~",
            "",
        }));
    }
    {
        expectParseError({"/fo", "foo.res", "/p", "foo.rc"}, lines({
            "<cli>: error: the /p option cannot be used with output format 'res'",
            " ... /p ...",
            "     ^~",
            "<cli>: note: the output format was inferred from the output filename",
            " ... /fo foo.res ...",
            "     ~~~~^~~~~~~",
            "",
        }));
    }
    {
        expectParseError({"/p", "foo.rc", "foo.o"}, lines({
            "<cli>: error: the /p option cannot be used with output format 'coff'",
            " ... /p ...",
            "     ^~",
            "<cli>: note: the output format was inferred from the output filename",
            " ... foo.o",
            "     ^~~~~",
            "",
        }));
    }
    {
        Options options;
        expectParse({"foo.rc"}, options);
        EXPECT_EQ(Options::InputFormat::rc, options.input_format);
        EXPECT_EQ(Options::OutputFormat::res, options.output_format);
        options.deinit();
    }
    {
        Options options;
        expectParse({"foo.rcpp"}, options);
        EXPECT_EQ(Options::Preprocess::no, options.preprocess);
        EXPECT_EQ(Options::InputFormat::rcpp, options.input_format);
        EXPECT_EQ(Options::OutputFormat::res, options.output_format);
        options.deinit();
    }
    {
        Options options;
        expectParse({"foo.rc", "foo.rcpp"}, options);
        EXPECT_EQ(Options::Preprocess::only, options.preprocess);
        EXPECT_EQ(Options::InputFormat::rc, options.input_format);
        EXPECT_EQ(Options::OutputFormat::rcpp, options.output_format);
        options.deinit();
    }
    {
        Options options;
        expectParse({"foo.rc", "foo.obj"}, options);
        EXPECT_EQ(Options::InputFormat::rc, options.input_format);
        EXPECT_EQ(Options::OutputFormat::coff, options.output_format);
        options.deinit();
    }
    {
        Options options;
        expectParse({"/fo", "foo.o", "foo.rc"}, options);
        EXPECT_EQ(Options::InputFormat::rc, options.input_format);
        EXPECT_EQ(Options::OutputFormat::coff, options.output_format);
        options.deinit();
    }
    {
        Options options;
        expectParse({"foo.res"}, options);
        EXPECT_EQ(Options::InputFormat::res, options.input_format);
        EXPECT_EQ(Options::OutputFormat::coff, options.output_format);
        options.deinit();
    }
    {
        Options options;
        expectParseWarning({"/:depfile", "foo.json", "foo.rc", "foo.rcpp"}, lines({
            "<cli>: warning: the /:depfile option was ignored because the output format is 'rcpp'",
            " ... /:depfile foo.json ...",
            "     ~~~~~~~~~~^~~~~~~~",
            "<cli>: note: the output format was inferred from the output filename",
            " ... foo.rcpp",
            "     ^~~~~~~~",
            "",
        }), options);
        EXPECT_EQ(Options::InputFormat::rc, options.input_format);
        EXPECT_EQ(Options::OutputFormat::rcpp, options.output_format);
        options.deinit();
    }
    {
        Options options;
        expectParseWarning({"/:depfile", "foo.json", "foo.res", "foo.o"}, lines({
            "<cli>: warning: the /:depfile option was ignored because the input format is 'res'",
            " ... /:depfile foo.json ...",
            "     ~~~~~~~~~~^~~~~~~~",
            "<cli>: note: the input format was inferred from the input filename",
            " ... foo.res ...",
            "     ^~~~~~~",
            "",
        }), options);
        EXPECT_EQ(Options::InputFormat::res, options.input_format);
        EXPECT_EQ(Options::OutputFormat::coff, options.output_format);
        options.deinit();
    }
}

TEST("maybeAppendRC") {
    char old_cwd[4096];
    EXPECT_EQ(true, getcwd(old_cwd, sizeof(old_cwd)) != nullptr);
    std::string tmpl = "/tmp/rc_cli_test_XXXXXX";
    const char *temp = mkdtemp(tmpl.data());
    EXPECT_EQ(true, temp != nullptr);
    if (temp == nullptr) return;
    EXPECT_EQ(0, chdir(temp));

    Options options;
    expectParse({"foo"}, options);
    EXPECT_EQ(std::string_view("foo"), inputFilename(options));

    std::FILE *file = std::fopen("foo", "wb");
    EXPECT_EQ(true, file != nullptr);
    if (file != nullptr) std::fclose(file);
    EXPECT_EQ(AllocatorError::Ok, options.maybeAppendRC(rc::utils::Io{}, rc::utils::Dir{}));
    EXPECT_EQ(std::string_view("foo"), inputFilename(options));

    unlink("foo");
    options.input_format = Options::InputFormat::res;
    EXPECT_EQ(AllocatorError::Ok, options.maybeAppendRC(rc::utils::Io{}, rc::utils::Dir{}));
    EXPECT_EQ(std::string_view("foo"), inputFilename(options));

    options.input_format = Options::InputFormat::rc;
    EXPECT_EQ(AllocatorError::Ok, options.maybeAppendRC(rc::utils::Io{}, rc::utils::Dir{}));
    EXPECT_EQ(std::string_view("foo.rc"), inputFilename(options));

    options.deinit();
    EXPECT_EQ(0, chdir(old_cwd));
    rmdir(temp);
}
