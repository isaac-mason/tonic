#include "rc/main.h"

#include <cerrno>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "rc/cli.h"
#include "rc/code_pages.h"
#include "rc/comments.h"
#include "rc/compile.h"
#include "rc/cvtres.h"
#include "rc/disjoint_code_page.h"
#include "rc/errors.h"
#include "rc/files.h"
#include "rc/preprocess.h"
#include "rc/source_mapping.h"
#include "rc/utils.h"

namespace rc {
namespace {

using cli::Options;

struct OwnedWriter {
    utils::Writer w = {};

    OwnedWriter() { reserve(4096); }
    OwnedWriter(const OwnedWriter &) = delete;
    OwnedWriter &operator=(const OwnedWriter &) = delete;
    ~OwnedWriter() {
        std::free(w.buffer);
        w.buffer = nullptr;
        w.capacity = 0;
        w.pos = 0;
    }

    void reserve(size_t needed) {
        if (needed <= w.capacity) return;
        size_t cap = w.capacity == 0 ? 4096 : w.capacity;
        while (cap < needed) {
            if (cap > static_cast<size_t>(-1) / 2) {
                cap = needed;
                break;
            }
            cap *= 2;
        }
        void *p = std::realloc(w.buffer, cap);
        if (p == nullptr) std::abort();
        w.buffer = static_cast<uint8_t *>(p);
        w.capacity = cap;
    }

    std::string_view bytes() const {
        if (w.buffer == nullptr || w.pos == 0) return std::string_view();
        return std::string_view(reinterpret_cast<const char *>(w.buffer), w.pos);
    }
};

std::string formatString(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    va_list copy;
    va_copy(copy, args);
    int len = std::vsnprintf(nullptr, 0, fmt, copy);
    va_end(copy);
    if (len < 0) {
        va_end(args);
        return std::string();
    }
    std::string out(static_cast<size_t>(len), '\0');
    std::vsnprintf(out.data(), out.size() + 1, fmt, args);
    va_end(args);
    return out;
}

const char *errorNameFromErrno(int err) {
    switch (err) {
    case ENOENT: return "FileNotFound";
    case EACCES: return "AccessDenied";
    case EPERM: return "PermissionDenied";
    case EISDIR: return "IsDir";
    case ENOTDIR: return "NotDir";
    case ENOSPC: return "NoSpaceLeft";
    case EEXIST: return "PathAlreadyExists";
    case EROFS: return "ReadOnlyFileSystem";
    case ENAMETOOLONG: return "NameTooLong";
    case EBADF: return "BadPathName";
    case EMFILE: return "ProcessFdQuotaExceeded";
    case ENFILE: return "SystemFdQuotaExceeded";
    case ENOMEM: return "SystemResources";
    case ELOOP: return "SymLinkLoop";
    default: return "Unexpected";
    }
}

struct FileReadResult {
    bool ok = false;
    int err = 0;
};

FileReadResult readAllFile(const char *path, std::string &out) {
    FileReadResult result;
    std::FILE *f = files::open(path, "rb");
    if (f == nullptr) {
        result.err = errno;
        return result;
    }
    char buf[65536];
    for (;;) {
        size_t n = std::fread(buf, 1, sizeof(buf), f);
        if (n > 0) out.append(buf, n);
        if (n < sizeof(buf)) {
            if (std::ferror(f)) {
                result.err = errno == 0 ? EIO : errno;
                std::fclose(f);
                return result;
            }
            if (std::feof(f)) break;
        }
    }
    std::fclose(f);
    result.ok = true;
    return result;
}

FileReadResult readAllStdin(std::string &out) {
    FileReadResult result;
    char buf[65536];
    for (;;) {
        size_t n = std::fread(buf, 1, sizeof(buf), stdin);
        if (n > 0) out.append(buf, n);
        if (n < sizeof(buf)) {
            if (std::ferror(stdin)) {
                result.err = errno == 0 ? EIO : errno;
                return result;
            }
            if (std::feof(stdin)) break;
        }
    }
    result.ok = true;
    return result;
}

int writeAllFile(const char *path, std::string_view data) {
    std::FILE *f = files::open(path, "wb");
    if (f == nullptr) return errno;
    const char *p = data.data();
    size_t remaining = data.size();
    while (remaining > 0) {
        size_t written = std::fwrite(p, 1, remaining, f);
        if (written == 0) {
            int err = errno == 0 ? EIO : errno;
            std::fclose(f);
            return err;
        }
        p += written;
        remaining -= written;
    }
    if (std::fclose(f) != 0) return errno ? errno : EIO;
    return 0;
}

int writeAllStream(std::FILE *f, std::string_view data) {
    const char *p = data.data();
    size_t remaining = data.size();
    while (remaining > 0) {
        size_t written = std::fwrite(p, 1, remaining, f);
        if (written == 0) return errno == 0 ? EIO : errno;
        p += written;
        remaining -= written;
    }
    if (std::fflush(f) != 0) return errno == 0 ? EIO : errno;
    return 0;
}

std::string_view sourceName(const Options::IoSource &source, const char *stdio_name) {
    if (source.tag == Options::IoSource::Tag::filename) {
        return std::string_view(source.filename);
    }
    return std::string_view(stdio_name);
}

/* Reproduces std.fs.path.dirname (posix). */
std::optional<std::string_view> dirnameOf(std::string_view path) {
    const size_t root_len = (!path.empty() && path[0] == '/') ? 1 : 0;
    size_t root_end_index = root_len;
    while (root_end_index < path.size() && path[root_end_index] == '/') root_end_index += 1;

    auto root = [&]() -> std::optional<std::string_view> {
        if (root_end_index == 0) return std::nullopt;
        return path.substr(0, root_len);
    };

    size_t end = path.size();
    while (true) {
        if (end == root_end_index) return std::nullopt;
        if (path[end - 1] != '/') break;
        end -= 1;
    }
    size_t start = end;
    while (true) {
        if (start == root_end_index) break;
        if (path[start - 1] == '/') break;
        start -= 1;
    }
    if (start == end) return std::nullopt;

    size_t prev_end = start;
    while (true) {
        if (prev_end == root_end_index) return root();
        if (path[prev_end - 1] != '/') break;
        prev_end -= 1;
    }
    size_t prev_start = prev_end;
    while (true) {
        if (prev_start == root_end_index) break;
        if (path[prev_start - 1] == '/') break;
        prev_start -= 1;
    }
    if (prev_start == prev_end) return root();
    return path.substr(0, prev_end);
}

int finishStream(std::FILE *f, std::string_view data) {
    int err = writeAllStream(f, data);
    if (f != stdout && std::fclose(f) != 0 && err == 0) err = errno == 0 ? EIO : errno;
    return err;
}

void stderrWriteAll(std::string_view data) {
    (void)writeAllStream(stderr, data);
}

struct ErrorHandler {
    bool server = false;

    void emitCliDiagnostics(utils::Io io, const std::vector<std::string_view> &args, cli::Diagnostics *diagnostics) {
        (void)server;
        (void)diagnostics->renderToStderr(io, args);
    }

    void emitAroDiagnostics(const std::string &errors, const char *fail_msg) {
        (void)server;
        if (!errors.empty()) stderrWriteAll(errors);
        utils::renderErrorMessageToStderr(utils::Io{}, utils::ErrorMessageType::err, "%s", fail_msg);
    }

    void emitDiagnostics(
        utils::Io io, utils::Dir cwd, std::string_view source,
        errors::Diagnostics *diagnostics, source_mapping::SourceMappings *mappings) {
        (void)server;
        (void)diagnostics->renderToStderr(io, cwd, source, mappings);
    }

    void emitMessage(utils::Io io, utils::ErrorMessageType msg_type, const std::string &msg) {
        (void)server;
        utils::renderErrorMessageToStderr(io, msg_type, "%s", msg.c_str());
    }

    void emitWriteFailure(utils::Io io, std::string_view name, int err) {
        emitMessage(io, utils::ErrorMessageType::err,
            formatString("unable to write output file '%s': %s", std::string(name).c_str(), errorNameFromErrno(err)));
    }
};

enum class IncludePathsError {
    Ok,
    UnsupportedAutoIncludesMachineType,
    MsvcIncludesNotFound,
    MingwIncludesNotFound,
};

std::optional<std::string> machineTagName(cvtres::CoffMachine machine) {
    switch (machine) {
    case cvtres::CoffMachine::AMD64: return "AMD64";
    case cvtres::CoffMachine::I386: return "I386";
    case cvtres::CoffMachine::ARMNT: return "ARMNT";
    case cvtres::CoffMachine::ARM64: return "ARM64";
    case cvtres::CoffMachine::ARM64EC: return "ARM64EC";
    case cvtres::CoffMachine::ARM64X: return "ARM64X";
    case cvtres::CoffMachine::IA64: return "IA64";
    case cvtres::CoffMachine::EBC: return "EBC";
    default: return std::nullopt;
    }
}

IncludePathsError getIncludePaths(
    Options::AutoIncludes auto_includes_option,
    std::string_view zig_lib_dir,
    cvtres::CoffMachine target_machine_type,
    std::vector<std::string> &out) {
    out.clear();
    if (auto_includes_option == Options::AutoIncludes::none) return IncludePathsError::Ok;

    const char *arch_name = nullptr;
    const char *window_arch = nullptr;
    switch (target_machine_type) {
    case cvtres::CoffMachine::AMD64:
        arch_name = "x86_64";
        window_arch = "x86_64";
        break;
    case cvtres::CoffMachine::I386:
        arch_name = "x86";
        window_arch = "x86";
        break;
    case cvtres::CoffMachine::ARMNT:
        arch_name = "thumb";
        window_arch = "thumb";
        break;
    case cvtres::CoffMachine::ARM64:
    case cvtres::CoffMachine::ARM64EC:
    case cvtres::CoffMachine::ARM64X:
        arch_name = "aarch64";
        window_arch = "aarch64";
        break;
    case cvtres::CoffMachine::IA64:
    case cvtres::CoffMachine::EBC:
        return IncludePathsError::UnsupportedAutoIncludesMachineType;
    default:
        return IncludePathsError::UnsupportedAutoIncludesMachineType;
    }

    if (auto_includes_option == Options::AutoIncludes::msvc) {
        return IncludePathsError::MsvcIncludesNotFound;
    }

    std::string base(zig_lib_dir);
    if (!base.empty() && base[base.size() - 1] != '/') base += '/';
    out.push_back(base + "libc/include/" + arch_name + "-windows-gnu");
    out.push_back(base + "libc/include/generic-mingw");
    out.push_back(base + "libc/include/" + window_arch + "-windows-any");
    out.push_back(base + "libc/include/any-windows-any");
    return IncludePathsError::Ok;
}

struct LazyIncludePaths {
    Options::AutoIncludes auto_includes_option;
    std::string zig_lib_dir;
    cvtres::CoffMachine target_machine_type;
    std::optional<std::vector<std::string>> resolved_include_paths;

    bool get(ErrorHandler &error_handler, utils::Io io, std::vector<std::string> &out) {
        (void)io;
        if (!resolved_include_paths.has_value()) {
            std::vector<std::string> paths;
            IncludePathsError err = getIncludePaths(
                auto_includes_option, zig_lib_dir, target_machine_type, paths);
            if (err != IncludePathsError::Ok) {
                switch (err) {
                case IncludePathsError::UnsupportedAutoIncludesMachineType: {
                    std::string tag = machineTagName(target_machine_type).value_or("UNKNOWN");
                    error_handler.emitMessage(utils::Io{}, utils::ErrorMessageType::err,
                        "automatic include path detection is not supported for target '" + tag + "'");
                    break;
                }
                case IncludePathsError::MsvcIncludesNotFound:
                    error_handler.emitMessage(utils::Io{}, utils::ErrorMessageType::err,
                        "MSVC include paths could not be automatically detected");
                    break;
                case IncludePathsError::MingwIncludesNotFound:
                    error_handler.emitMessage(utils::Io{}, utils::ErrorMessageType::err,
                        "MinGW include paths could not be automatically detected");
                    break;
                case IncludePathsError::Ok:
                    break;
                }
                error_handler.emitMessage(utils::Io{}, utils::ErrorMessageType::note,
                    "to disable auto includes, use the option /:auto-includes none");
                return false;
            }
            resolved_include_paths = std::move(paths);
        }
        out = *resolved_include_paths;
        return true;
    }
};

void appendAroArgs(
    std::vector<std::string> &argv, const Options &options,
    const std::vector<std::string> &system_include_paths,
    const char *include_env_value) {
    argv.push_back("-E");
    argv.push_back("--comments");
    argv.push_back("-fuse-line-directives");
    argv.push_back("-fgnuc-version=4.2.1");
    argv.push_back("--target=x86_64-windows-msvc");
    argv.push_back("--emulate=msvc");
    argv.push_back("-nostdinc");
    argv.push_back("-DRC_INVOKED");
    argv.push_back("-D_WIN32");
    for (const std::string &extra_include_path : options.extra_include_paths) {
        argv.push_back("-I");
        argv.push_back(extra_include_path);
    }
    for (const std::string &include_path : system_include_paths) {
        argv.push_back("-isystem");
        argv.push_back(include_path);
    }
    if (!options.ignore_include_env_var) {
        const char *INCLUDE = include_env_value != nullptr ? include_env_value : "";
#ifdef _WIN32
        constexpr char delimiter = ';';
#else
        constexpr char delimiter = ':';
#endif
        utils::TokenizeAny it = utils::tokenizeAny(INCLUDE, std::string_view(&delimiter, 1));
        while (std::optional<std::string_view> include_path = it.next()) {
            argv.push_back("-isystem");
            argv.push_back(std::string(*include_path));
        }
    }
    for (const auto &entry : options.symbols) {
        if (entry.second.tag == Options::SymbolAction::define) {
            argv.push_back("-D");
            argv.push_back(entry.first + "=" + entry.second.define);
        } else {
            argv.push_back("-U");
            argv.push_back(entry.first);
        }
    }
}

std::string jsonEscape(std::string_view str) {
    std::string out;
    for (unsigned char c : str) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\b': out += "\\b"; break;
        case '\f': out += "\\f"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                out += formatString("\\u%04x", c);
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

std::string depfileJson(const std::vector<std::string> &list) {
    if (list.empty()) return "[]";
    std::string out = "[\n";
    for (size_t i = 0; i < list.size(); i++) {
        out += "  \"";
        out += jsonEscape(list[i]);
        out += "\"";
        if (i + 1 < list.size()) out += ",";
        out += "\n";
    }
    out += "]";
    return out;
}

const char *parseResErrorName(cvtres::ParseResError err) {
    switch (err) {
    case cvtres::ParseResError::Ok: return "Ok";
    case cvtres::ParseResError::OutOfMemory: return "OutOfMemory";
    case cvtres::ParseResError::InvalidPreface: return "InvalidPreface";
    case cvtres::ParseResError::ImpossibleSize: return "ImpossibleSize";
    case cvtres::ParseResError::HeaderSizeMismatch: return "HeaderSizeMismatch";
    case cvtres::ParseResError::ReadFailed: return "ReadFailed";
    case cvtres::ParseResError::EndOfStream: return "EndOfStream";
    }
    return "Unexpected";
}

const char *writeCoffErrorName(cvtres::WriteCoffError err) {
    switch (err) {
    case cvtres::WriteCoffError::Ok: return "Ok";
    case cvtres::WriteCoffError::OutOfMemory: return "OutOfMemory";
    case cvtres::WriteCoffError::DuplicateResource: return "DuplicateResource";
    case cvtres::WriteCoffError::ResourceDataTooLong: return "ResourceDataTooLong";
    case cvtres::WriteCoffError::TotalResourceDataTooLong: return "TotalResourceDataTooLong";
    case cvtres::WriteCoffError::StringTableOverflow: return "StringTableOverflow";
    case cvtres::WriteCoffError::WriteFailed: return "WriteFailed";
    }
    return "Unexpected";
}

bool formatNameOrOrdinal(const res::NameOrOrdinal &value, std::string &out) {
    OwnedWriter ow;
    for (int attempt = 0; attempt < 16; attempt++) {
        ow.w.pos = 0;
        if (value.format(&ow.w) == utils::Writer::Error::Ok) {
            out.assign(ow.bytes());
            return true;
        }
        ow.reserve(ow.w.capacity * 2 + 64);
    }
    return false;
}

bool formatResourceType(const res::NameOrOrdinal &value, std::string &out) {
    res::FmtResourceType fmt = value.fmtResourceType();
    OwnedWriter ow;
    for (int attempt = 0; attempt < 16; attempt++) {
        ow.w.pos = 0;
        if (fmt.format(&ow.w) == utils::Writer::Error::Ok) {
            out.assign(ow.bytes());
            return true;
        }
        ow.reserve(ow.w.capacity * 2 + 64);
    }
    return false;
}

bool formatLanguage(const res::Language &value, std::string &out) {
    OwnedWriter ow;
    for (int attempt = 0; attempt < 16; attempt++) {
        ow.w.pos = 0;
        if (value.format(&ow.w) == utils::Writer::Error::Ok) {
            out.assign(ow.bytes());
            return true;
        }
        ow.reserve(ow.w.capacity * 2 + 64);
    }
    return false;
}

int runMain(int argc, char **argv) {
    utils::Io io{};
    std::vector<std::string> args;
    args.reserve(static_cast<size_t>(argc > 0 ? argc : 0));
    for (int i = 0; i < argc; i++) {
        args.emplace_back(argv[i] != nullptr ? argv[i] : "");
    }

    if (args.size() < 2) {
        OwnedWriter ow;
        cli::writeUsage(&ow.w, "tonic rc");
        (void)writeAllStream(stdout, ow.bytes());
        return 1;
    }

    std::string zig_lib_dir;
    if (args[1].rfind("--zig-lib=", 0) == 0) {
        zig_lib_dir = args[1].substr(10);
    } else {
        stderrWriteAll("error: bad --zig-lib= arg\n");
        return 1;
    }
    std::vector<std::string_view> cli_args;
    for (size_t i = 2; i < args.size(); i++) cli_args.push_back(args[i]);

    bool zig_integration = false;
    if (!cli_args.empty() && cli_args[0] == "--zig-integration") {
        zig_integration = true;
        cli_args.clear();
        for (size_t i = 3; i < args.size(); i++) cli_args.push_back(args[i]);
    }

    ErrorHandler error_handler;
    error_handler.server = zig_integration;

    cli::Diagnostics cli_diagnostics = cli::Diagnostics::init();
    Options options;
    cli::ParseError parse_err = cli::parse(io, cli_args, &cli_diagnostics, options);
    if (parse_err != cli::ParseError::Ok) {
        if (parse_err == cli::ParseError::ParseError) {
            error_handler.emitCliDiagnostics(io, cli_args, &cli_diagnostics);
            return 1;
        }
        cli_diagnostics.deinit();
        return 1;
    }
    (void)options.maybeAppendRC(io, utils::Dir{});

    if (!zig_integration) {
        (void)cli_diagnostics.renderToStderr(io, cli_args);
        if (!cli_diagnostics.errors.empty()) {
            stderrWriteAll("\n");
        }
    }

    if (options.print_help_and_exit) {
        OwnedWriter ow;
        cli::writeUsage(&ow.w, "tonic rc");
        if (int err = writeAllStream(stdout, ow.bytes())) {
            error_handler.emitWriteFailure(io, "<stdout>", err);
            return 1;
        }
        cli_diagnostics.deinit();
        options.deinit();
        return 0;
    }

    options.verbose = false;

    compile::Dependencies dependencies = compile::Dependencies::init();
    compile::Dependencies *maybe_dependencies = options.depfile_path.has_value() ? &dependencies : nullptr;

    LazyIncludePaths include_paths;
    include_paths.auto_includes_option = options.auto_includes;
    include_paths.zig_lib_dir = zig_lib_dir;
    include_paths.target_machine_type = options.coff_options.target;

    std::optional<std::string> include_variable = files::variable("INCLUDE");
    const char *include_env = include_variable ? include_variable->c_str() : nullptr;

    std::string full_input;
    if (options.input_format == Options::InputFormat::rc &&
        options.preprocess != Options::Preprocess::no) {
        std::vector<std::string> system_include_paths;
        if (!include_paths.get(error_handler, io, system_include_paths)) return 1;

        std::vector<std::string> pp_argv;
        pp_argv.push_back("arocc");
        appendAroArgs(pp_argv, options, system_include_paths, include_env);
        switch (options.input_source.tag) {
        case Options::IoSource::Tag::stdio:
            pp_argv.push_back("-");
            break;
        case Options::IoSource::Tag::filename:
            pp_argv.push_back(options.input_source.filename);
            break;
        }

        std::string pp_output;
        std::string pp_errors;
        if (!preprocess(pp_argv, pp_output, pp_errors, maybe_dependencies)) {
            error_handler.emitAroDiagnostics(pp_errors, "failed during preprocessing");
            return 1;
        }
        full_input = std::move(pp_output);
    } else {
        switch (options.input_source.tag) {
        case Options::IoSource::Tag::stdio: {
            FileReadResult read = readAllStdin(full_input);
            if (!read.ok) {
                error_handler.emitMessage(io, utils::ErrorMessageType::err,
                    formatString("unable to read input from stdin: %s", errorNameFromErrno(read.err)));
                return 1;
            }
            break;
        }
        case Options::IoSource::Tag::filename: {
            FileReadResult read = readAllFile(options.input_source.filename.c_str(), full_input);
            if (!read.ok) {
                error_handler.emitMessage(io, utils::ErrorMessageType::err,
                    formatString("unable to read input file path '%s': %s",
                        options.input_source.filename.c_str(), errorNameFromErrno(read.err)));
                return 1;
            }
            break;
        }
        }
    }

    if (options.preprocess == Options::Preprocess::only) {
        int write_err = 0;
        switch (options.output_source.tag) {
        case Options::IoSource::Tag::stdio:
            write_err = writeAllStream(stdout, full_input);
            break;
        case Options::IoSource::Tag::filename:
            write_err = writeAllFile(options.output_source.filename.c_str(), full_input);
            break;
        }
        if (write_err != 0) {
            error_handler.emitWriteFailure(io, sourceName(options.output_source, "<stdout>"), write_err);
            return 1;
        }
        cli_diagnostics.deinit();
        options.deinit();
        dependencies.deinit();
        return 0;
    }

    const bool need_intermediate_res =
        options.output_format == Options::OutputFormat::coff &&
        options.input_format != Options::InputFormat::res;
    std::string res_stream_name;
    std::FILE *res_output_file = nullptr;
    std::string res_output_path;
    bool res_stream_from_output = false;
    std::string res_data;

    auto cleanupResOutput = [&]() {
        if (res_output_file != nullptr && res_output_file != stdout) {
            std::fclose(res_output_file);
        }
        res_output_file = nullptr;
        if (!res_output_path.empty()) {
            files::remove(res_output_path.c_str());
            res_output_path.clear();
        }
    };

    if (need_intermediate_res) {
        res_stream_name = "<in-memory intermediate res>";
    } else if (options.input_format == Options::InputFormat::res) {
        res_stream_name = std::string(sourceName(options.input_source, "<stdin>"));
        switch (options.input_source.tag) {
        case Options::IoSource::Tag::stdio: {
            FileReadResult read = readAllStdin(res_data);
            if (!read.ok) {
                error_handler.emitMessage(io, utils::ErrorMessageType::err,
                    formatString("unable to read res file path '%s': %s",
                        options.input_source.filename.c_str(), errorNameFromErrno(read.err)));
                return 1;
            }
            break;
        }
        case Options::IoSource::Tag::filename: {
            FileReadResult read = readAllFile(options.input_source.filename.c_str(), res_data);
            if (!read.ok) {
                error_handler.emitMessage(io, utils::ErrorMessageType::err,
                    formatString("unable to read res file path '%s': %s",
                        options.input_source.filename.c_str(), errorNameFromErrno(read.err)));
                return 1;
            }
            break;
        }
        }
    } else {
        res_stream_name = std::string(sourceName(options.output_source, "<stdout>"));
        res_stream_from_output = true;
        switch (options.output_source.tag) {
        case Options::IoSource::Tag::stdio:
            res_output_file = stdout;
            break;
        case Options::IoSource::Tag::filename: {
            res_output_path = options.output_source.filename;
            res_output_file = files::open(res_output_path.c_str(), "wb");
            if (res_output_file == nullptr) {
                int err = errno;
                error_handler.emitMessage(io, utils::ErrorMessageType::err,
                    formatString("unable to create output file '%s': %s",
                        options.output_source.filename.c_str(), errorNameFromErrno(err)));
                return 1;
            }
            break;
        }
        }
    }

    cvtres::ParsedResources resources = cvtres::ParsedResources::init();

    if (options.input_format != Options::InputFormat::res) {
        source_mapping::ParseAndRemoveLineCommandsOptions mapping_opts;
        if (options.input_source.tag == Options::IoSource::Tag::filename) {
            mapping_opts.initial_filename = options.input_source.filename;
        }
        source_mapping::ParseLineCommandsResult mapping_results;
        source_mapping::ParseAndRemoveLineCommandsError map_err =
            source_mapping::parseAndRemoveLineCommandsAlloc(full_input, mapping_opts, mapping_results);
        switch (map_err) {
        case source_mapping::ParseAndRemoveLineCommandsError::Ok:
            break;
        case source_mapping::ParseAndRemoveLineCommandsError::InvalidLineCommand:
            error_handler.emitMessage(io, utils::ErrorMessageType::err,
                "invalid line command in the preprocessed source");
            if (options.preprocess == Options::Preprocess::no) {
                error_handler.emitMessage(io, utils::ErrorMessageType::note,
                    "line commands must be of the format: #line <num> \"<path>\"");
            } else {
                error_handler.emitMessage(io, utils::ErrorMessageType::note,
                    "this is likely to be a bug, please report it");
            }
            cleanupResOutput();
            return 1;
        case source_mapping::ParseAndRemoveLineCommandsError::LineNumberOverflow:
            error_handler.emitMessage(io, utils::ErrorMessageType::err,
                formatString("line number count exceeded maximum of %zu", SIZE_MAX));
            cleanupResOutput();
            return 1;
        case source_mapping::ParseAndRemoveLineCommandsError::OutOfMemory:
            cleanupResOutput();
            return 1;
        }

        code_pages::SupportedCodePage default_code_page =
            options.default_code_page.value_or(code_pages::SupportedCodePage::windows1252);
        bool has_disjoint_code_page = disjoint_code_page::hasDisjointCodePage(
            mapping_results.result, &mapping_results.mappings, default_code_page);

        std::string final_input;
        if (comments::removeCommentsAlloc(mapping_results.result, &mapping_results.mappings, final_input) !=
            comments::RemoveCommentsError::Ok) {
            cleanupResOutput();
            return 1;
        }

        errors::Diagnostics diagnostics = errors::Diagnostics::init();

        std::vector<std::string> system_include_paths;
        if (!include_paths.get(error_handler, io, system_include_paths)) {
            cleanupResOutput();
            return 1;
        }
        std::vector<std::string_view> system_include_views;
        for (const std::string &path : system_include_paths) system_include_views.push_back(path);
        std::vector<std::string_view> extra_include_views;
        for (const std::string &path : options.extra_include_paths) extra_include_views.push_back(path);

        compile::CompileOptions compile_options;
        compile_options.cwd = utils::Dir{};
        compile_options.diagnostics = &diagnostics;
        compile_options.source_mappings = &mapping_results.mappings;
        compile_options.dependencies = maybe_dependencies;
        compile_options.default_code_page = default_code_page;
        compile_options.disjoint_code_page = has_disjoint_code_page;
        compile_options.ignore_include_env_var = options.ignore_include_env_var;
        compile_options.extra_include_paths = extra_include_views;
        compile_options.system_include_paths = system_include_views;
        compile_options.default_language_id = options.default_language_id;
        compile_options.verbose = options.verbose;
        compile_options.null_terminate_string_table_strings = options.null_terminate_string_table_strings;
        compile_options.max_string_literal_codepoints = options.max_string_literal_codepoints;
        compile_options.silent_duplicate_control_ids = options.silent_duplicate_control_ids;
        compile_options.warn_instead_of_error_on_invalid_code_page =
            options.warn_instead_of_error_on_invalid_code_page;
        if (include_env != nullptr) {
            compile_options.include_env_value = std::string_view(include_env);
        }

        OwnedWriter out_buf;
        compile::CompileError compile_err = compile::CompileError::Ok;
        for (int attempt = 0; attempt < 24; attempt++) {
            out_buf.w.pos = 0;
            compile_err = compile::compile(io, final_input, &out_buf.w, compile_options);
            if (compile_err != compile::CompileError::WriteFailed) break;
            out_buf.reserve(out_buf.w.capacity < 4096 ? 4096 : out_buf.w.capacity * 2);
        }
        if (compile_err == compile::CompileError::ParseError ||
            compile_err == compile::CompileError::CompileFailed) {
            error_handler.emitDiagnostics(
                io, utils::Dir{}, final_input, &diagnostics, &mapping_results.mappings);
            cleanupResOutput();
            return 1;
        }
        if (compile_err != compile::CompileError::Ok) {
            cleanupResOutput();
            return 1;
        }

        if (res_output_file != nullptr) {
            int write_err = finishStream(res_output_file, out_buf.bytes());
            res_output_file = nullptr;
            if (write_err != 0) {
                error_handler.emitWriteFailure(io, res_stream_name, write_err);
                cleanupResOutput();
                return 1;
            }
        }

        if (!zig_integration) {
            (void)diagnostics.renderToStderr(
                io, utils::Dir{}, final_input, &mapping_results.mappings);
        }

        if (options.depfile_path.has_value()) {
            const std::string &depfile_path = *options.depfile_path;
            std::string dep_json = depfileJson(dependencies.list);
            int write_err = writeAllFile(depfile_path.c_str(), dep_json);
            if (write_err != 0) {
                error_handler.emitMessage(io, utils::ErrorMessageType::err,
                    formatString("unable to create depfile '%s': %s",
                        depfile_path.c_str(), errorNameFromErrno(write_err)));
                return 1;
            }
        }

        diagnostics.deinit();
        if (options.output_format != Options::OutputFormat::coff) {
            res_output_path.clear();
            cli_diagnostics.deinit();
            options.deinit();
            dependencies.deinit();
            return 0;
        }
        res_data.assign(out_buf.bytes());
    }

    // output_format is coff here (checked in the non-res branch as well).
    if (options.output_format != Options::OutputFormat::coff) {
        resources.deinit();
        cli_diagnostics.deinit();
        options.deinit();
        dependencies.deinit();
        return 0;
    }

    utils::Reader reader = utils::Reader::fixed(res_data);
    cvtres::ParseResOptions parse_opts;
    parse_opts.max_size = res_data.size();
    cvtres::ParseResError res_err = cvtres::parseRes(&reader, parse_opts, resources);
    if (res_err != cvtres::ParseResError::Ok) {
        error_handler.emitMessage(io, utils::ErrorMessageType::err,
            formatString("unable to parse res from '%s': %s",
                res_stream_name.c_str(), parseResErrorName(res_err)));
        cleanupResOutput();
        return 1;
    }

    std::string coff_name = std::string(sourceName(options.output_source, "<stdout>"));
    std::FILE *coff_file = nullptr;
    std::string coff_path;
    switch (options.output_source.tag) {
    case Options::IoSource::Tag::stdio:
        coff_file = stdout;
        break;
    case Options::IoSource::Tag::filename: {
        coff_path = options.output_source.filename;
        coff_file = files::open(coff_path.c_str(), "wb");
        if (coff_file == nullptr) {
            int err = errno;
            error_handler.emitMessage(io, utils::ErrorMessageType::err,
                formatString("unable to create output file '%s': %s",
                    options.output_source.filename.c_str(), errorNameFromErrno(err)));
            return 1;
        }
        break;
    }
    }

    auto cleanupCoff = [&]() {
        if (coff_file != nullptr && coff_file != stdout) std::fclose(coff_file);
        coff_file = nullptr;
        if (!coff_path.empty()) {
            files::remove(coff_path.c_str());
            coff_path.clear();
        }
    };

    OwnedWriter coff_buf;
    cvtres::Diagnostics cvtres_diagnostics{};
    cvtres::WriteCoffError write_err = cvtres::WriteCoffError::Ok;
    for (int attempt = 0; attempt < 24; attempt++) {
        coff_buf.w.pos = 0;
        cvtres_diagnostics = cvtres::Diagnostics{};
        write_err = cvtres::writeCoff(&coff_buf.w, resources.list, options.coff_options, &cvtres_diagnostics);
        if (write_err != cvtres::WriteCoffError::WriteFailed) break;
        coff_buf.reserve(coff_buf.w.capacity < 4096 ? 4096 : coff_buf.w.capacity * 2);
    }
    if (write_err != cvtres::WriteCoffError::Ok) {
        switch (write_err) {
        case cvtres::WriteCoffError::DuplicateResource: {
            const cvtres::Resource &resource = resources.list[cvtres_diagnostics.duplicate_resource];
            std::string id_s, type_s, lang_s;
            formatNameOrOrdinal(resource.name_value, id_s);
            formatResourceType(resource.type_value, type_s);
            formatLanguage(resource.language, lang_s);
            error_handler.emitMessage(io, utils::ErrorMessageType::err,
                "duplicate resource [id: " + id_s + ", type: " + type_s +
                    ", language: " + lang_s + "]");
            break;
        }
        case cvtres::WriteCoffError::ResourceDataTooLong: {
            const cvtres::Resource &resource = resources.list[cvtres_diagnostics.overflow_resource];
            std::string id_s, type_s, lang_s;
            formatNameOrOrdinal(resource.name_value, id_s);
            formatResourceType(resource.type_value, type_s);
            formatLanguage(resource.language, lang_s);
            error_handler.emitMessage(io, utils::ErrorMessageType::err,
                "resource has a data length that is too large to be written into a coff section");
            error_handler.emitMessage(io, utils::ErrorMessageType::note,
                "the resource with the invalid size is [id: " + id_s + ", type: " + type_s +
                    ", language: " + lang_s + "]");
            break;
        }
        case cvtres::WriteCoffError::TotalResourceDataTooLong: {
            const cvtres::Resource &resource = resources.list[cvtres_diagnostics.overflow_resource];
            std::string id_s, type_s, lang_s;
            formatNameOrOrdinal(resource.name_value, id_s);
            formatResourceType(resource.type_value, type_s);
            formatLanguage(resource.language, lang_s);
            error_handler.emitMessage(io, utils::ErrorMessageType::err,
                "total resource data exceeds the maximum of the coff 'size of raw data' field");
            error_handler.emitMessage(io, utils::ErrorMessageType::note,
                "size overflow occurred when attempting to write this resource: [id: " + id_s +
                    ", type: " + type_s + ", language: " + lang_s + "]");
            break;
        }
        default:
            error_handler.emitMessage(io, utils::ErrorMessageType::err,
                formatString("unable to write coff output file '%s': %s",
                    coff_name.c_str(), writeCoffErrorName(write_err)));
            break;
        }
        cleanupCoff();
        return 1;
    }

    int close_err = finishStream(coff_file, coff_buf.bytes());
    coff_file = nullptr;
    if (close_err != 0) {
        error_handler.emitWriteFailure(io, coff_name, close_err);
        cleanupCoff();
        return 1;
    }
    coff_path.clear();
    (void)res_stream_from_output;

    resources.deinit();
    cli_diagnostics.deinit();
    options.deinit();
    dependencies.deinit();
    return 0;
}

} // namespace

int rcMain(int argc, char **argv) {
    return runMain(argc, argv);
}

} // namespace rc
