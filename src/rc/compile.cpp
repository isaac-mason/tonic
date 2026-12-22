#include "rc/compile.h"

#include <array>
#include <cassert>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "rc/ani.h"
#include "rc/bmp.h"
#include "rc/files.h"
#include "rc/ico.h"
#include "rc/parse.h"
#include "rc/windows1252.h"

namespace rc {
namespace compile {

namespace {

template <typename T, size_t N>
static T mapGet(const std::array<rc::StaticStringMapEntry<T>, N> &map, std::string_view key) {
    for (const auto &entry : map) {
        if (utils::asciiEqlIgnoreCase(entry.key, key)) return entry.value;
    }
    assert(false);
    return T{};
}

template <typename T, size_t N>
static std::optional<T> mapLookup(
    const std::array<rc::StaticStringMapEntry<T>, N> &map, std::string_view key) {
    for (const auto &entry : map) {
        if (utils::asciiEqlIgnoreCase(entry.key, key)) return entry.value;
    }
    return std::nullopt;
}

static std::optional<res::ControlClass> controlClassLookup(std::string_view key) {
    for (const auto &entry : rc::ControlClass::map) {
        if (utils::asciiEqlIgnoreCase(entry.first, key)) return entry.second;
    }
    return std::nullopt;
}

static bool languageEqual(res::Language a, res::Language b) {
    return a.primary_language_id == b.primary_language_id &&
           a.sublanguage_id == b.sublanguage_id;
}

// Reproduces std.Io.Writer's Allocating writer used for in-memory data buffers.
struct DynBufferGuard {
    utils::Writer *w;

    ~DynBufferGuard() {
        std::free(w->buffer);
        w->buffer = nullptr;
        w->capacity = 0;
        w->pos = 0;
    }
};

static CompileError dynEnsure(utils::Writer *w, size_t extra) {
    if (w->pos > SIZE_MAX - extra) return CompileError::OutOfMemory;
    size_t needed = w->pos + extra;
    if (needed <= w->capacity) return CompileError::Ok;
    size_t cap = w->capacity == 0 ? 4096 : w->capacity;
    while (cap < needed) {
        if (cap > SIZE_MAX / 2) {
            cap = needed;
            break;
        }
        cap *= 2;
    }
    void *p = std::realloc(w->buffer, cap);
    if (p == nullptr) return CompileError::OutOfMemory;
    w->buffer = static_cast<uint8_t *>(p);
    w->capacity = cap;
    return CompileError::Ok;
}

static CompileError dynWriteAll(utils::Writer *w, std::string_view bytes) {
    CompileError err = dynEnsure(w, bytes.size());
    if (err != CompileError::Ok) return err;
    if (w->writeAll(bytes) != utils::Writer::Error::Ok) return CompileError::WriteFailed;
    return CompileError::Ok;
}

template <typename T>
static CompileError dynWriteInt(utils::Writer *w, T value) {
    CompileError err = dynEnsure(w, sizeof(T));
    if (err != CompileError::Ok) return err;
    if (w->writeInt<T>(value) != utils::Writer::Error::Ok) return CompileError::WriteFailed;
    return CompileError::Ok;
}

static std::string_view dynWritten(const utils::Writer &w) {
    if (w.buffer == nullptr || w.pos == 0) return std::string_view();
    return std::string_view(reinterpret_cast<const char *>(w.buffer), w.pos);
}

static CompileError safeWriteAll(utils::Writer *w, std::string_view bytes) {
    if (w->writeAll(bytes) != utils::Writer::Error::Ok) return CompileError::WriteFailed;
    return CompileError::Ok;
}

template <typename T>
static CompileError safeWriteInt(utils::Writer *w, T value) {
    if (w->writeInt<T>(value) != utils::Writer::Error::Ok) return CompileError::WriteFailed;
    return CompileError::Ok;
}

static CompileError safeWriteNameOrOrdinal(utils::Writer *w, const res::NameOrOrdinal &value) {
    if (value.write(w) != utils::Writer::Error::Ok) return CompileError::WriteFailed;
    return CompileError::Ok;
}

static CompileError writeUtf16Units(
    utils::Writer *w, std::u16string_view units, bool include_null) {
    for (char16_t unit : units) {
        CompileError err = dynWriteInt<uint16_t>(w, static_cast<uint16_t>(unit));
        if (err != CompileError::Ok) return err;
    }
    if (include_null) return dynWriteInt<uint16_t>(w, 0);
    return CompileError::Ok;
}

// Reproduces std.mem.sliceTo for a slice of u16.
static std::u16string_view sliceToNull(std::u16string_view str) {
    for (size_t i = 0; i < str.size(); i++) {
        if (str[i] == 0) return str.substr(0, i);
    }
    return str;
}

static bool hasNullByte(std::string_view str) {
    if (str.empty()) return false;
    return std::memchr(str.data(), 0, str.size()) != nullptr;
}

static lex::Token invalidToken() {
    lex::Token token;
    token.id = lex::Token::Id::invalid;
    token.start = 0;
    token.end = 0;
    token.line_number = 1;
    return token;
}

static errors::ErrorDetailsWithoutCodePage detailsFor(
    errors::ErrorDetails::Error err, lex::Token token) {
    errors::ErrorDetailsWithoutCodePage details;
    details.err = err;
    details.token = token;
    return details;
}

static errors::DiagnosticsContext errContext(Compiler *self, lex::Token token) {
    errors::DiagnosticsContext ctx;
    ctx.diagnostics = self->diagnostics;
    ctx.token = token;
    ctx.code_page = self->input_code_pages->getForToken(token);
    return ctx;
}

// Reproduces Compiler.addErrorDetails.
static CompileError addErrorDetails(
    Compiler *self, errors::ErrorDetailsWithoutCodePage details_without_code_page) {
    errors::ErrorDetails details;
    details.err = details_without_code_page.err;
    details.code_page = self->input_code_pages->getForToken(details_without_code_page.token);
    details.token = details_without_code_page.token;
    details.token_span_start = details_without_code_page.token_span_start;
    details.token_span_end = details_without_code_page.token_span_end;
    details.type = details_without_code_page.type;
    details.print_source_line = details_without_code_page.print_source_line;
    details.extra = details_without_code_page.extra;
    if (self->diagnostics->append(details) != errors::AllocatorError::Ok) {
        return CompileError::OutOfMemory;
    }
    return CompileError::Ok;
}

// Reproduces Compiler.addErrorDetailsAndFail.
static CompileError addErrorDetailsAndFail(
    Compiler *self, errors::ErrorDetailsWithoutCodePage details_without_code_page) {
    CompileError err = addErrorDetails(self, details_without_code_page);
    if (err != CompileError::Ok) return err;
    return CompileError::CompileFailed;
}

static CompileError putDiagString(Compiler *self, std::string_view str, uint32_t &out) {
    if (self->diagnostics->putString(str, out) != errors::AllocatorError::Ok) {
        return CompileError::OutOfMemory;
    }
    return CompileError::Ok;
}

// Reproduces std.fs.path.isAbsolute.
static bool isAbsolutePath(std::string_view path) {
    return !path.empty() && path[0] == '/';
}

// Reproduces std.fs.path.dirname.
static std::optional<std::string_view> dirnamePath(std::string_view path) {
    if (path.empty()) return std::nullopt;
    size_t end = path.size();
    while (end > 1 && path[end - 1] == '/') end -= 1;
    size_t slash = path.rfind('/', end - 1);
    if (slash == std::string_view::npos) return std::nullopt;
    if (slash == 0) return std::string_view("/");
    return path.substr(0, slash);
}

// Reproduces std.fs.path.join for two components.
static std::string joinPath(std::string_view dir, std::string_view path) {
    if (dir.empty()) return std::string(path);
    if (path.empty()) return std::string(dir);
    if (dir.back() == '/') return std::string(dir) + std::string(path);
    return std::string(dir) + "/" + std::string(path);
}

static errors::ErrorDetails::FileOpenError::FileOpenErrorEnum errnoToFileOpen(int err) {
    switch (err) {
    case ENOENT: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::FileNotFound;
    case EACCES: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::AccessDenied;
    case EPERM: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::PermissionDenied;
    case EISDIR: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::IsDir;
    case ENOTDIR: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::NotDir;
    case ENAMETOOLONG: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::NameTooLong;
    case ELOOP: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::SymLinkLoop;
    case ENOSPC: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::NoSpaceLeft;
    case EMFILE: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::ProcessFdQuotaExceeded;
    case ENFILE: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::SystemFdQuotaExceeded;
    default: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::Unexpected;
    }
}

static OpenSearchPathError openSearchPathDir(
    utils::Dir dir, utils::Io io, std::string_view path, utils::Dir &out) {
    (void)dir;
    (void)io;
    out = utils::Dir{};
    if (hasNullByte(path)) return OpenSearchPathError::BadPathName;
    std::string p(path);
    bool directory = false;
    if (int status = files::status(p.c_str(), directory)) {
        switch (status) {
        case ENOENT: return OpenSearchPathError::FileNotFound;
        case EACCES: return OpenSearchPathError::AccessDenied;
        case EPERM: return OpenSearchPathError::PermissionDenied;
        case ELOOP: return OpenSearchPathError::SymLinkLoop;
        case ENAMETOOLONG: return OpenSearchPathError::NameTooLong;
        case EMFILE: return OpenSearchPathError::ProcessFdQuotaExceeded;
        case ENFILE: return OpenSearchPathError::SystemFdQuotaExceeded;
        case ENODEV: return OpenSearchPathError::NoDevice;
        case ENOMEM: return OpenSearchPathError::SystemResources;
        default: return OpenSearchPathError::Unexpected;
        }
    }
    if (!directory) return OpenSearchPathError::NotDir;
    return OpenSearchPathError::Ok;
}

struct OpenedFile {
    bool ok = false;
    errors::ErrorDetails::FileOpenError::FileOpenErrorEnum err =
        errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::Unexpected;
    std::vector<uint8_t> bytes;
};

static OpenedFile openFileRead(std::string_view path) {
    OpenedFile result;
    std::string p(path);
    bool directory = false;
    if (int status = files::status(p.c_str(), directory)) {
        result.err = errnoToFileOpen(status);
        return result;
    }
    if (directory) {
        result.err = errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::IsDir;
        return result;
    }
    std::FILE *file = files::open(p.c_str(), "rb");
    if (file == nullptr) {
        result.err = errnoToFileOpen(errno);
        return result;
    }
    uint8_t buf[4096];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), file)) > 0) {
        result.bytes.insert(result.bytes.end(), buf, buf + n);
    }
    if (std::ferror(file)) {
        std::fclose(file);
        result.err = errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::Unexpected;
        return result;
    }
    std::fclose(file);
    result.ok = true;
    return result;
}

struct SearchFileResult {
    bool ok = false;
    errors::ErrorDetails::FileOpenError::FileOpenErrorEnum err =
        errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::FileNotFound;
    std::vector<uint8_t> bytes;
};

// Reproduces Compiler.searchForFile.
static SearchFileResult searchForFile(Compiler *self, std::string_view path) {
    if (isAbsolutePath(path)) {
        OpenedFile file = openFileRead(path);
        if (!file.ok) {
            SearchFileResult result;
            result.ok = false;
            result.err = file.err;
            return result;
        }
        if (self->dependencies != nullptr) {
            self->dependencies->list.push_back(std::string(path));
        }
    }

    bool have_first_error = false;
    errors::ErrorDetails::FileOpenError::FileOpenErrorEnum first_error =
        errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::FileNotFound;
    for (const SearchDir &search_dir : self->search_dirs) {
        std::string opened_path;
        if (isAbsolutePath(path)) {
            opened_path = std::string(path);
        } else {
            opened_path = search_dir.path.has_value()
                ? joinPath(*search_dir.path, path)
                : std::string(path);
        }
        OpenedFile file = openFileRead(opened_path);
        if (file.ok) {
            if (self->dependencies != nullptr) {
                std::string joined = search_dir.path.has_value()
                    ? joinPath(*search_dir.path, path)
                    : std::string(path);
                self->dependencies->list.push_back(std::move(joined));
            }
            SearchFileResult result;
            result.ok = true;
            result.bytes = std::move(file.bytes);
            return result;
        } else if (!have_first_error) {
            first_error = file.err;
            have_first_error = true;
        }
    }
    SearchFileResult result;
    result.ok = false;
    result.err = have_first_error ? first_error :
        errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::FileNotFound;
    return result;
}

struct ResourceHeaderGuard {
    Compiler::ResourceHeader *h;

    ~ResourceHeaderGuard() { h->deinit(); }
};

struct IconDirGuard {
    ico::IconDir *d;

    ~IconDirGuard() { d->deinit(); }
};

struct DialogOptionalStatementValues {
    uint32_t style = res::WS::SYSMENU | res::WS::BORDER | res::WS::POPUP;
    uint32_t exstyle = 0;
    std::optional<res::NameOrOrdinal> class_ = std::nullopt;
    std::optional<res::NameOrOrdinal> menu = std::nullopt;
    std::optional<Compiler::FontStatementValues> font = std::nullopt;
    std::optional<lex::Token> caption = std::nullopt;
};

static void applyToMemoryFlags(
    res::MemoryFlags *flags, const std::vector<lex::Token> &tokens, std::string_view source);
static void applyToGroupMemoryFlags(
    res::MemoryFlags *flags, const std::vector<lex::Token> &tokens, std::string_view source);
static void applyToOptionalStatements(
    res::Language *language, uint32_t *version, uint32_t *characteristics,
    const std::vector<ast::Node *> &statements, std::string_view source,
    const ast::CodePageLookup *code_page_lookup);
static CompileError iconReadError(
    Compiler *self, ico::ReadError err, std::string_view filename, lex::Token token,
    res::RT predefined_type);
static CompileError writeDialogHeaderAndStrings(
    Compiler *self, ast::Node::Dialog *node, utils::Writer *data_writer,
    rc::ResourceType resource, const DialogOptionalStatementValues *optional_statement_values,
    literals::Number x, literals::Number y, literals::Number width, literals::Number height);
static CompileError writeDialogControl(
    Compiler *self, ast::Node::ControlStatement *control, utils::Writer *data_writer,
    rc::ResourceType resource, uint32_t bytes_written_so_far,
    std::unordered_map<uint32_t, ast::Node::ControlStatement *> *controls_by_id);
static res::ParseAcceleratorKeyStringError evaluateAcceleratorKeyExpressionRaw(
    Compiler *self, ast::Node *node, bool is_virt, uint16_t &out);

static CompileError dynWriteNameOrOrdinal(utils::Writer *w, const res::NameOrOrdinal &value) {
    CompileError err = dynEnsure(w, value.byteLen());
    if (err != CompileError::Ok) return err;
    if (value.write(w) != utils::Writer::Error::Ok) return CompileError::WriteFailed;
    return CompileError::Ok;
}

static void applyToMemoryFlags(
    res::MemoryFlags *flags, const std::vector<lex::Token> &tokens, std::string_view source) {
    for (const lex::Token &token : tokens) {
        rc::CommonResourceAttributes attribute =
            mapGet(rc::CommonResourceAttributes_map, token.slice(source));
        flags->set(attribute);
    }
}

// Reproduces Compiler.applyToGroupMemoryFlags.
static void applyToGroupMemoryFlags(
    res::MemoryFlags *flags, const std::vector<lex::Token> &tokens, std::string_view source) {
    res::MemoryFlags initial_flags = *flags;
    auto bit = [](rc::CommonResourceAttributes attribute) -> uint16_t {
        return static_cast<uint16_t>(1u << static_cast<uint8_t>(attribute));
    };
    uint16_t flags_set = 0;
    for (const lex::Token &token : tokens) {
        rc::CommonResourceAttributes attribute =
            mapGet(rc::CommonResourceAttributes_map, token.slice(source));
        flags_set = static_cast<uint16_t>(flags_set | bit(attribute));
    }
    if ((flags_set & bit(rc::CommonResourceAttributes::preload)) == 0) return;

    for (const lex::Token &token : tokens) {
        rc::CommonResourceAttributes attribute =
            mapGet(rc::CommonResourceAttributes_map, token.slice(source));
        switch (attribute) {
        case rc::CommonResourceAttributes::preload:
        case rc::CommonResourceAttributes::loadoncall:
            flags->set(attribute);
            break;
        default:
            break;
        }
    }
    if (flags->value == initial_flags.value) return;

    uint16_t shared_set = static_cast<uint16_t>(
        bit(rc::CommonResourceAttributes::discardable) |
        bit(rc::CommonResourceAttributes::shared) |
        bit(rc::CommonResourceAttributes::pure));
    bool discardable_shared_or_pure_specified = (flags_set & shared_set) != 0;
    for (const lex::Token &token : tokens) {
        rc::CommonResourceAttributes attribute =
            mapGet(rc::CommonResourceAttributes_map, token.slice(source));
        flags->setGroup(attribute, !discardable_shared_or_pure_specified);
    }
}

// Reproduces Compiler.applyToOptionalStatements.
static void applyToOptionalStatements(
    res::Language *language, uint32_t *version, uint32_t *characteristics,
    const std::vector<ast::Node *> &statements, std::string_view source,
    const ast::CodePageLookup *code_page_lookup) {
    for (ast::Node *node : statements) {
        switch (node->id) {
        case ast::Node::Id::language_statement: {
            ast::Node::LanguageStatement *language_statement =
                reinterpret_cast<ast::Node::LanguageStatement *>(node);
            *language = Compiler::languageFromLanguageStatement(
                language_statement, source, code_page_lookup);
            break;
        }
        case ast::Node::Id::simple_statement: {
            ast::Node::SimpleStatement *simple_statement =
                reinterpret_cast<ast::Node::SimpleStatement *>(node);
            std::optional<rc::OptionalStatements> statement_type = mapLookup(
                rc::OptionalStatements_map,
                simple_statement->identifier.slice(source));
            if (!statement_type.has_value()) continue;
            literals::Number result = Compiler::evaluateNumberExpression(
                simple_statement->value, source, code_page_lookup);
            switch (*statement_type) {
            case rc::OptionalStatements::version:
                *version = result.value;
                break;
            case rc::OptionalStatements::characteristics:
                *characteristics = result.value;
                break;
            default:
                assert(false);
                break;
            }
            break;
        }
        default:
            break;
        }
    }
}

// Reproduces Compiler.iconReadError.
static CompileError iconReadError(
    Compiler *self, ico::ReadError err, std::string_view filename, lex::Token token,
    res::RT predefined_type) {
    uint32_t filename_string_index = 0;
    CompileError put_err = putDiagString(self, filename, filename_string_index);
    if (put_err != CompileError::Ok) return put_err;
    errors::ErrorDetailsWithoutCodePage details =
        detailsFor(errors::ErrorDetails::Error::icon_read_error, token);
    errors::ErrorDetails::IconReadError icon_error;
    icon_error.err = errors::ErrorDetails::IconReadError::enumFromError(err);
    if (predefined_type == res::RT::GROUP_ICON) {
        icon_error.icon_type = errors::ErrorDetails::IconReadError::IconType::icon;
    } else {
        assert(predefined_type == res::RT::GROUP_CURSOR);
        icon_error.icon_type = errors::ErrorDetails::IconReadError::IconType::cursor;
    }
    icon_error.filename_string_index = filename_string_index;
    details.extra.icon_read_error = icon_error;
    return addErrorDetailsAndFail(self, details);
}

// Reproduces Compiler.evaluateAcceleratorKeyExpression.
static res::ParseAcceleratorKeyStringError evaluateAcceleratorKeyExpressionRaw(
    Compiler *self, ast::Node *node, bool is_virt, uint16_t &out) {
    if (node->isNumberExpression()) {
        out = Compiler::evaluateNumberExpression(node, self->source, self->input_code_pages).asWord();
        return res::ParseAcceleratorKeyStringError::Ok;
    }
    assert(node->isStringLiteral());
    ast::Node::Literal *literal = reinterpret_cast<ast::Node::Literal *>(node);
    literals::SourceBytes bytes{literal->token.slice(self->source),
        self->input_code_pages->getForToken(literal->token)};
    size_t column = literal->token.calculateColumn(self->source, 8, std::nullopt);
    literals::StringParseOptions options;
    options.start_column = column;
    options.diagnostics = errContext(self, literal->token);
    options.output_code_page = self->output_code_pages->getForToken(literal->token);
    return res::parseAcceleratorKeyString(bytes, is_virt, options, out);
}

// Reproduces Compiler.writeDialogHeaderAndStrings.
static CompileError writeDialogHeaderAndStrings(
    Compiler *self, ast::Node::Dialog *node, utils::Writer *data_writer,
    rc::ResourceType resource, const DialogOptionalStatementValues *optional_statement_values,
    literals::Number x, literals::Number y, literals::Number width, literals::Number height) {
    CompileError err = CompileError::Ok;
    if (resource == rc::ResourceType::dialogex) {
        uint32_t help_id = 0;
        if (node->help_id != nullptr) {
            help_id = Compiler::evaluateNumberExpression(
                node->help_id, self->source, self->input_code_pages).value;
        }
        if ((err = dynWriteInt<uint16_t>(data_writer, 1)) != CompileError::Ok) return err;
        if ((err = dynWriteInt<uint16_t>(data_writer, 0xFFFF)) != CompileError::Ok) return err;
        if ((err = dynWriteInt<uint32_t>(data_writer, help_id)) != CompileError::Ok) return err;
        if ((err = dynWriteInt<uint32_t>(data_writer, optional_statement_values->exstyle)) !=
            CompileError::Ok) return err;
        if ((err = dynWriteInt<uint32_t>(data_writer, optional_statement_values->style)) !=
            CompileError::Ok) return err;
    } else {
        if ((err = dynWriteInt<uint32_t>(data_writer, optional_statement_values->style)) !=
            CompileError::Ok) return err;
        if ((err = dynWriteInt<uint32_t>(data_writer, optional_statement_values->exstyle)) !=
            CompileError::Ok) return err;
    }
    if ((err = dynWriteInt<uint16_t>(
             data_writer, static_cast<uint16_t>(node->controls.size()))) != CompileError::Ok) {
        return err;
    }
    if ((err = dynWriteInt<uint16_t>(data_writer, x.asWord())) != CompileError::Ok) return err;
    if ((err = dynWriteInt<uint16_t>(data_writer, y.asWord())) != CompileError::Ok) return err;
    if ((err = dynWriteInt<uint16_t>(data_writer, width.asWord())) != CompileError::Ok) return err;
    if ((err = dynWriteInt<uint16_t>(data_writer, height.asWord())) != CompileError::Ok) return err;

    if (optional_statement_values->menu.has_value()) {
        err = dynWriteNameOrOrdinal(data_writer, *optional_statement_values->menu);
        if (err != CompileError::Ok) return err;
    } else {
        err = dynWriteInt<uint16_t>(data_writer, 0);
        if (err != CompileError::Ok) return err;
    }
    if (optional_statement_values->class_.has_value()) {
        err = dynWriteNameOrOrdinal(data_writer, *optional_statement_values->class_);
        if (err != CompileError::Ok) return err;
    } else {
        err = dynWriteInt<uint16_t>(data_writer, 0);
        if (err != CompileError::Ok) return err;
    }
    if (optional_statement_values->caption.has_value()) {
        std::u16string parsed;
        err = self->parseQuotedStringAsWideString(*optional_statement_values->caption, parsed);
        if (err != CompileError::Ok) return err;
        err = writeUtf16Units(data_writer, parsed, true);
        if (err != CompileError::Ok) return err;
    } else {
        err = dynWriteInt<uint16_t>(data_writer, 0);
        if (err != CompileError::Ok) return err;
    }
    if (optional_statement_values->font.has_value()) {
        return self->writeDialogFont(resource, *optional_statement_values->font, data_writer);
    }
    return CompileError::Ok;
}

// Reproduces Compiler.writeDialogControl.
static CompileError writeDialogControl(
    Compiler *self, ast::Node::ControlStatement *control, utils::Writer *data_writer,
    rc::ResourceType resource, uint32_t bytes_written_so_far,
    std::unordered_map<uint32_t, ast::Node::ControlStatement *> *controls_by_id) {
    rc::Control control_type = mapGet(rc::Control_map, control->type.slice(self->source));
    CompileError err = CompileError::Ok;

    uint8_t num_padding = Compiler::numPaddingBytesNeeded(bytes_written_so_far);
    if (num_padding == 1 || num_padding == 3) {
        errors::ErrorDetailsWithoutCodePage details = detailsFor(
            errors::ErrorDetails::Error::rc_would_miscompile_control_padding, control->type);
        details.type = errors::ErrorDetails::Type::warning;
        err = addErrorDetails(self, details);
        if (err != CompileError::Ok) return err;
        details = detailsFor(
            errors::ErrorDetails::Error::rc_would_miscompile_control_padding, control->type);
        details.type = errors::ErrorDetails::Type::note;
        details.print_source_line = false;
        err = addErrorDetails(self, details);
        if (err != CompileError::Ok) return err;
    }
    for (uint8_t i = 0; i < num_padding; i++) {
        if ((err = dynWriteInt<uint8_t>(data_writer, 0)) != CompileError::Ok) return err;
    }

    uint32_t style = res::getImpliedStyle(control_type);
    if (control->style != nullptr) {
        style = Compiler::evaluateFlagsExpressionWithDefault(
            res::getImpliedStyle(control_type), control->style, self->source,
            self->input_code_pages);
    }
    uint32_t exstyle = 0;
    if (control->exstyle != nullptr) {
        exstyle = Compiler::evaluateFlagsExpressionWithDefault(
            0, control->exstyle, self->source, self->input_code_pages);
    }

    switch (resource) {
    case rc::ResourceType::dialog:
        if ((err = dynWriteInt<uint32_t>(data_writer, style)) != CompileError::Ok) return err;
        if ((err = dynWriteInt<uint32_t>(data_writer, exstyle)) != CompileError::Ok) return err;
        break;
    case rc::ResourceType::dialogex: {
        uint32_t help_id = 0;
        if (control->help_id != nullptr) {
            help_id = Compiler::evaluateNumberExpression(
                control->help_id, self->source, self->input_code_pages).value;
        }
        if ((err = dynWriteInt<uint32_t>(data_writer, help_id)) != CompileError::Ok) return err;
        if ((err = dynWriteInt<uint32_t>(data_writer, exstyle)) != CompileError::Ok) return err;
        if ((err = dynWriteInt<uint32_t>(data_writer, style)) != CompileError::Ok) return err;
        break;
    }
    default:
        assert(false);
        return CompileError::Ok;
    }

    literals::Number control_x = Compiler::evaluateNumberExpression(
        control->x, self->source, self->input_code_pages);
    literals::Number control_y = Compiler::evaluateNumberExpression(
        control->y, self->source, self->input_code_pages);
    literals::Number control_width = Compiler::evaluateNumberExpression(
        control->width, self->source, self->input_code_pages);
    literals::Number control_height = Compiler::evaluateNumberExpression(
        control->height, self->source, self->input_code_pages);
    if ((err = dynWriteInt<uint16_t>(data_writer, control_x.asWord())) != CompileError::Ok) return err;
    if ((err = dynWriteInt<uint16_t>(data_writer, control_y.asWord())) != CompileError::Ok) return err;
    if ((err = dynWriteInt<uint16_t>(data_writer, control_width.asWord())) != CompileError::Ok) return err;
    if ((err = dynWriteInt<uint16_t>(data_writer, control_height.asWord())) != CompileError::Ok) return err;

    literals::Number control_id = Compiler::evaluateNumberExpression(
        control->id, self->source, self->input_code_pages);
    uint32_t control_id_for_map = 0;
    switch (resource) {
    case rc::ResourceType::dialog:
        if ((err = dynWriteInt<uint16_t>(data_writer, control_id.asWord())) != CompileError::Ok) return err;
        control_id_for_map = control_id.asWord();
        break;
    case rc::ResourceType::dialogex:
        if ((err = dynWriteInt<uint32_t>(data_writer, control_id.value)) != CompileError::Ok) return err;
        control_id_for_map = control_id.value;
        break;
    default:
        assert(false);
        break;
    }
    auto found = controls_by_id->find(control_id_for_map);
    if (found != controls_by_id->end()) {
        if (!self->silent_duplicate_control_ids) {
            errors::ErrorDetailsWithoutCodePage details = detailsFor(
                errors::ErrorDetails::Error::control_id_already_defined,
                control->id->getFirstToken());
            details.type = errors::ErrorDetails::Type::warning;
            details.token_span_end = control->id->getLastToken();
            details.extra.number = control_id_for_map;
            err = addErrorDetails(self, details);
            if (err != CompileError::Ok) return err;
            details = detailsFor(
                errors::ErrorDetails::Error::control_id_already_defined,
                found->second->id->getFirstToken());
            details.type = errors::ErrorDetails::Type::note;
            details.token_span_end = found->second->id->getLastToken();
            details.extra.number = control_id_for_map;
            err = addErrorDetails(self, details);
            if (err != CompileError::Ok) return err;
        }
    } else {
        controls_by_id->emplace(control_id_for_map, control);
    }

    std::optional<res::ControlClass> control_class = res::fromControl(control_type);
    if (control_class.has_value()) {
        res::NameOrOrdinal ordinal(static_cast<uint16_t>(*control_class));
        err = dynWriteNameOrOrdinal(data_writer, ordinal);
        if (err != CompileError::Ok) return err;
    } else {
        ast::Node *class_node = control->class_node;
        assert(class_node != nullptr);
        if (class_node->isNumberExpression()) {
            literals::Number number = Compiler::evaluateNumberExpression(
                class_node, self->source, self->input_code_pages);
            res::NameOrOrdinal ordinal(number.asWord());
            errors::ErrorDetailsWithoutCodePage details = detailsFor(
                errors::ErrorDetails::Error::rc_would_miscompile_control_class_ordinal,
                class_node->getFirstToken());
            details.type = errors::ErrorDetails::Type::warning;
            details.token_span_end = class_node->getLastToken();
            err = addErrorDetails(self, details);
            if (err != CompileError::Ok) return err;
            details = detailsFor(
                errors::ErrorDetails::Error::rc_would_miscompile_control_class_ordinal,
                class_node->getFirstToken());
            details.type = errors::ErrorDetails::Type::note;
            details.print_source_line = false;
            details.token_span_end = class_node->getLastToken();
            err = addErrorDetails(self, details);
            if (err != CompileError::Ok) return err;
            err = dynWriteNameOrOrdinal(data_writer, ordinal);
            if (err != CompileError::Ok) return err;
        } else if (class_node->isStringLiteral()) {
            ast::Node::Literal *literal_node = reinterpret_cast<ast::Node::Literal *>(class_node);
            std::u16string parsed;
            err = self->parseQuotedStringAsWideString(literal_node->token, parsed);
            if (err != CompileError::Ok) return err;
            std::optional<res::ControlClass> class_from_wide = rc::ControlClass::fromWideString(parsed);
            if (class_from_wide.has_value()) {
                res::NameOrOrdinal ordinal(static_cast<uint16_t>(*class_from_wide));
                err = dynWriteNameOrOrdinal(data_writer, ordinal);
                if (err != CompileError::Ok) return err;
            } else {
                std::u16string_view parsed_terminated = sliceToNull(parsed);
                res::NameOrOrdinal name{std::u16string(parsed_terminated)};
                err = dynWriteNameOrOrdinal(data_writer, name);
                if (err != CompileError::Ok) return err;
            }
        } else {
            ast::Node::Literal *literal_node = reinterpret_cast<ast::Node::Literal *>(class_node);
            std::string_view literal_slice = literal_node->token.slice(self->source);
            std::optional<res::ControlClass> class_from_map = controlClassLookup(literal_slice);
            assert(class_from_map.has_value());
            res::NameOrOrdinal ordinal(static_cast<uint16_t>(*class_from_map));
            err = dynWriteNameOrOrdinal(data_writer, ordinal);
            if (err != CompileError::Ok) return err;
        }
    }

    if (control->text.has_value()) {
        lex::Token text_token = *control->text;
        literals::SourceBytes bytes{text_token.slice(self->source),
            self->input_code_pages->getForToken(text_token)};
        if (text_token.isStringLiteral()) {
            std::u16string text;
            err = self->parseQuotedStringAsWideString(text_token, text);
            if (err != CompileError::Ok) return err;
            res::NameOrOrdinal name(std::move(text));
            err = dynWriteNameOrOrdinal(data_writer, name);
            if (err != CompileError::Ok) return err;
        } else {
            assert(text_token.id == lex::Token::Id::number);
            literals::Number number = literals::parseNumberLiteral(bytes);
            res::NameOrOrdinal ordinal(number.asWord());
            err = dynWriteNameOrOrdinal(data_writer, ordinal);
            if (err != CompileError::Ok) return err;
        }
    } else {
        err = dynWriteInt<uint16_t>(data_writer, 0);
        if (err != CompileError::Ok) return err;
    }

    utils::Writer extra_data_buf{};
    DynBufferGuard extra_data_guard{&extra_data_buf};
    for (ast::Node *data_expression : control->extra_data) {
        Compiler::Data data{};
        err = self->evaluateDataExpression(data_expression, data);
        if (err != CompileError::Ok) return err;
        utils::Writer::Error write_err = data.write(&extra_data_buf);
        data.deinit();
        if (write_err != utils::Writer::Error::Ok) return CompileError::WriteFailed;
        if (extra_data_buf.pos > UINT16_MAX) {
            errors::ErrorDetailsWithoutCodePage details = detailsFor(
                errors::ErrorDetails::Error::control_extra_data_size_exceeds_max, control->type);
            err = addErrorDetails(self, details);
            if (err != CompileError::Ok) return err;
            details = detailsFor(
                errors::ErrorDetails::Error::control_extra_data_size_exceeds_max,
                data_expression->getFirstToken());
            details.type = errors::ErrorDetails::Type::note;
            details.token_span_end = data_expression->getLastToken();
            return addErrorDetailsAndFail(self, details);
        }
    }
    uint16_t extra_data_size = static_cast<uint16_t>(extra_data_buf.pos);
    if ((err = dynWriteInt<uint16_t>(data_writer, extra_data_size)) != CompileError::Ok) return err;
    return dynWriteAll(data_writer, dynWritten(extra_data_buf));
}

} // namespace

static CompileError mapOpenSearchError(OpenSearchPathError err) {
    switch (err) {
    case OpenSearchPathError::Ok: return CompileError::Ok;
    case OpenSearchPathError::FileNotFound: return CompileError::FileNotFound;
    case OpenSearchPathError::AccessDenied: return CompileError::AccessDenied;
    case OpenSearchPathError::PermissionDenied: return CompileError::PermissionDenied;
    case OpenSearchPathError::BadPathName: return CompileError::BadPathName;
    default: return CompileError::FileNotFound;
    }
}

static errors::ErrorDetails::FileOpenError::FileOpenErrorEnum fileOpenFromSearchError(
    OpenSearchPathError err) {
    switch (err) {
    case OpenSearchPathError::Ok: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::Unexpected;
    case OpenSearchPathError::FileNotFound: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::FileNotFound;
    case OpenSearchPathError::NotDir: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::NotDir;
    case OpenSearchPathError::AccessDenied: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::AccessDenied;
    case OpenSearchPathError::PermissionDenied: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::PermissionDenied;
    case OpenSearchPathError::SymLinkLoop: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::SymLinkLoop;
    case OpenSearchPathError::ProcessFdQuotaExceeded: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::ProcessFdQuotaExceeded;
    case OpenSearchPathError::SystemFdQuotaExceeded: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::SystemFdQuotaExceeded;
    case OpenSearchPathError::NoDevice: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::NoDevice;
    case OpenSearchPathError::SystemResources: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::SystemResources;
    case OpenSearchPathError::NetworkNotFound: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::NetworkNotFound;
    case OpenSearchPathError::NameTooLong: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::NameTooLong;
    case OpenSearchPathError::BadPathName: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::BadPathName;
    case OpenSearchPathError::Canceled: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::Canceled;
    case OpenSearchPathError::Unexpected: return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::Unexpected;
    }
    return errors::ErrorDetails::FileOpenError::FileOpenErrorEnum::Unexpected;
}

Dependencies Dependencies::init() {
    Dependencies self{};
    return self;
}

void Dependencies::deinit() {
    list.clear();
}

CompileError compile(
    utils::Io io, std::string_view source, utils::Writer *writer, CompileOptions options) {
    lex::Lexer::LexerOptions lexer_options;
    lexer_options.default_code_page = options.default_code_page;
    lexer_options.source_mappings = options.source_mappings;
    lexer_options.max_string_literal_codepoints = options.max_string_literal_codepoints;
    lex::Lexer lexer = lex::Lexer::init(source, lexer_options);
    parse::Parser::Options parser_options;
    parser_options.warn_instead_of_error_on_invalid_code_page =
        options.warn_instead_of_error_on_invalid_code_page;
    parser_options.disjoint_code_page = options.disjoint_code_page;
    parse::Parser parser = parse::Parser::init(&lexer, parser_options);
    ast::Tree *tree = nullptr;
    parse::Parser::Error parse_err = parser.parse(options.diagnostics, tree);
    if (parse_err != parse::Parser::Error::Ok) {
        return parse_err == parse::Parser::Error::OutOfMemory
            ? CompileError::OutOfMemory
            : CompileError::ParseError;
    }

    std::vector<SearchDir> search_dirs;
    if (options.source_mappings != nullptr) {
        std::string_view root_path = options.source_mappings->files.get(
            options.source_mappings->root_filename_offset);
        std::optional<std::string_view> root_dir_path = dirnamePath(root_path);
        if (root_dir_path.has_value()) {
            utils::Dir root_dir{};
            OpenSearchPathError root_err =
                openSearchPathDir(options.cwd, io, *root_dir_path, root_dir);
            if (root_err != OpenSearchPathError::Ok) {
                tree->deinit();
                delete tree;
                return mapOpenSearchError(root_err);
            }
            SearchDir search_dir{};
            search_dir.dir = root_dir;
            search_dir.path = std::string(*root_dir_path);
            search_dirs.push_back(std::move(search_dir));
        }
    }

    utils::Dir cwd_dir{};
    OpenSearchPathError cwd_err = openSearchPathDir(options.cwd, io, ".", cwd_dir);
    if (cwd_err != OpenSearchPathError::Ok) {
        errors::ErrorDetails details;
        details.err = errors::ErrorDetails::Error::failed_to_open_cwd;
        details.token = invalidToken();
        details.code_page = code_pages::SupportedCodePage::utf8;
        details.print_source_line = false;
        errors::ErrorDetails::FileOpenError file_open_error;
        file_open_error.err = errors::ErrorDetails::FileOpenError::enumFromError(
            fileOpenFromSearchError(cwd_err));
        file_open_error.filename_string_index = 0;
        details.extra.file_open_error = file_open_error;
        if (options.diagnostics->append(details) != errors::AllocatorError::Ok) {
            tree->deinit();
            delete tree;
            return CompileError::OutOfMemory;
        }
        tree->deinit();
        delete tree;
        return CompileError::CompileFailed;
    }
    {
        SearchDir search_dir{};
        search_dir.dir = cwd_dir;
        search_dir.path = std::nullopt;
        search_dirs.push_back(std::move(search_dir));
    }
    for (std::string_view extra_include_path : options.extra_include_paths) {
        utils::Dir dir{};
        if (openSearchPathDir(options.cwd, io, extra_include_path, dir) !=
            OpenSearchPathError::Ok) {
            continue;
        }
        SearchDir search_dir{};
        search_dir.dir = dir;
        search_dir.path = std::string(extra_include_path);
        search_dirs.push_back(std::move(search_dir));
    }
    for (std::string_view system_include_path : options.system_include_paths) {
        utils::Dir dir{};
        if (openSearchPathDir(options.cwd, io, system_include_path, dir) !=
            OpenSearchPathError::Ok) {
            continue;
        }
        SearchDir search_dir{};
        search_dir.dir = dir;
        search_dir.path = std::string(system_include_path);
        search_dirs.push_back(std::move(search_dir));
    }
    if (!options.ignore_include_env_var) {
        std::string_view INCLUDE = options.include_env_value.has_value()
            ? *options.include_env_value
            : std::string_view();
#ifdef _WIN32
        constexpr std::string_view delimiter = ";";
#else
        constexpr std::string_view delimiter = ":";
#endif
        utils::TokenizeAny it = utils::tokenizeAny(INCLUDE, delimiter);
        while (std::optional<std::string_view> search_path = it.next()) {
            utils::Dir dir{};
            if (openSearchPathDir(options.cwd, io, *search_path, dir) !=
                OpenSearchPathError::Ok) {
                continue;
            }
            SearchDir search_dir{};
            search_dir.dir = dir;
            search_dir.path = std::string(*search_path);
            search_dirs.push_back(std::move(search_dir));
        }
    }

    Compiler compiler{};
    compiler.source = source;
    compiler.io = io;
    compiler.cwd = options.cwd;
    compiler.diagnostics = options.diagnostics;
    compiler.dependencies = options.dependencies;
    compiler.input_code_pages = &tree->input_code_pages;
    compiler.output_code_pages = &tree->output_code_pages;
    compiler.search_dirs = std::move(search_dirs);
    compiler.null_terminate_string_table_strings = options.null_terminate_string_table_strings;
    compiler.silent_duplicate_control_ids = options.silent_duplicate_control_ids;
    if (options.default_language_id.has_value()) {
        compiler.state.language = res::Language::fromInt(*options.default_language_id);
    }

    CompileError result = compiler.writeRoot(tree->root(), writer);
    compiler.state.string_tables.deinit();
    compiler.state.font_dir.deinit();
    tree->deinit();
    delete tree;
    return result;
}

void SearchDir::deinit(utils::Io io) {
    (void)io;
    path = std::nullopt;
}

void FontDir::deinit() {
    fonts.clear();
    ids.clear();
}

CompileError FontDir::add(Font font, lex::Token id_token) {
    ids.emplace(font.id, id_token);
    fonts.push_back(std::move(font));
    return CompileError::Ok;
}

CompileError FontDir::writeResData(Compiler *compiler, utils::Writer *writer) {
    if (fonts.empty()) return CompileError::Ok;

    uint16_t num_fonts = static_cast<uint16_t>(fonts.size());
    uint32_t data_size = 2u + (2u + 150u) * static_cast<uint32_t>(num_fonts);

    Compiler::ResourceHeader header{};
    ResourceHeaderGuard header_guard{&header};
    literals::SourceBytes name_bytes;
    name_bytes.slice = "FONTDIR";
    name_bytes.code_page = code_pages::SupportedCodePage::windows1252;
    res::NameOrOrdinal name_value;
    if (res::NameOrOrdinal::nameFromString(name_bytes, name_value) !=
        res::AllocatorError::Ok) {
        return CompileError::OutOfMemory;
    }
    header.name_value = std::move(name_value);
    header.type_value = res::NameOrOrdinal(static_cast<uint16_t>(res::RT::FONTDIR));
    header.memory_flags = res::MemoryFlags::defaults(res::RT::FONTDIR);
    header.language = compiler->state.language;
    header.version = compiler->state.version;
    header.characteristics = compiler->state.characteristics;
    header.data_size = data_size;

    CompileError err = header.writeAssertNoOverflow(writer);
    if (err != CompileError::Ok) return err;
    if ((err = safeWriteInt<uint16_t>(writer, num_fonts)) != CompileError::Ok) return err;
    for (const Font &font : fonts) {
        if ((err = safeWriteInt<uint16_t>(writer, font.id)) != CompileError::Ok) return err;
        err = safeWriteAll(writer, std::string_view(
            reinterpret_cast<const char *>(font.header_bytes.data()),
            font.header_bytes.size()));
        if (err != CompileError::Ok) return err;
        const char zeros[2] = {0, 0};
        err = safeWriteAll(writer, std::string_view(zeros, 2));
        if (err != CompileError::Ok) return err;
    }
    return Compiler::writeDataPadding(writer, data_size);
}

static bool blockIsSet(const StringTable::Block &block, uint8_t index) {
    return (block.set_indexes & (static_cast<uint16_t>(1u) << index)) != 0;
}

static bool blockFindFirstSet(const StringTable::Block &block, uint8_t &out) {
    for (uint8_t i = 0; i < 16; i++) {
        if (blockIsSet(block, i)) {
            out = i;
            return true;
        }
    }
    return false;
}

static uint8_t blockHighestSet(const StringTable::Block &block) {
    for (int i = 15; i >= 0; i--) {
        if (blockIsSet(block, static_cast<uint8_t>(i))) return static_cast<uint8_t>(i);
    }
    assert(false);
    return 0;
}

// Reproduces StringTable.Block.getInsertionIndex.
static std::optional<uint8_t> blockGetInsertionIndex(
    const StringTable::Block &self, uint8_t index) {
    assert(!blockIsSet(self, index));
    uint8_t first_set = 0;
    if (!blockFindFirstSet(self, first_set)) return std::nullopt;
    if (first_set > index) return 0;
    uint8_t last_set = blockHighestSet(self);
    if (index > last_set) return std::nullopt;
    uint8_t bit = static_cast<uint8_t>(first_set + 1);
    uint8_t insertion_index = 1;
    while (bit != index) {
        if (blockIsSet(self, bit)) insertion_index += 1;
        bit += 1;
    }
    return insertion_index;
}

// Reproduces StringTable.Block.getTokenIndex.
static std::optional<uint8_t> blockGetTokenIndex(
    const StringTable::Block &self, uint8_t string_index) {
    size_t count = self.strings.size();
    if (count == 0) return std::nullopt;
    if (count == 1) return 0;
    uint8_t first_set = 0;
    if (!blockFindFirstSet(self, first_set)) {
        assert(false);
        return std::nullopt;
    }
    if (first_set == string_index) return 0;
    uint8_t last_set = blockHighestSet(self);
    if (last_set == string_index) return static_cast<uint8_t>(count - 1);
    if (first_set == last_set) return std::nullopt;
    uint8_t bit = static_cast<uint8_t>(first_set + 1);
    uint8_t token_index = 1;
    while (bit < last_set) {
        if (blockIsSet(self, bit)) {
            if (bit == string_index) return token_index;
            token_index += 1;
        }
        bit += 1;
    }
    return std::nullopt;
}

// Reproduces StringTable.Block.trimToDoubleNUL.
static std::u16string_view trimToDoubleNUL(std::u16string_view str) {
    bool last_was_null = false;
    for (size_t i = 0; i < str.size(); i++) {
        if (str[i] == 0) {
            if (last_was_null) return str.substr(0, i - 1);
            last_was_null = true;
        } else {
            last_was_null = false;
        }
    }
    return str;
}

// Reproduces std.mem.trimEnd for a slice of u16 containing zeroes.
static std::u16string_view trimEndZeros(std::u16string_view str) {
    size_t end = str.size();
    while (end > 0 && str[end - 1] == 0) end -= 1;
    return str.substr(0, end);
}

void StringTable::Block::applyAttributes(
    ast::Node::StringTable *string_table, std::string_view source,
    const ast::CodePageLookup *code_page_lookup) {
    applyToMemoryFlags(&memory_flags, string_table->common_resource_attributes, source);
    res::Language dummy_language{};
    applyToOptionalStatements(&dummy_language, &version, &characteristics,
        string_table->optional_statements, source, code_page_lookup);
}

CompileError StringTable::Block::writeResData(
    Compiler *compiler, res::Language language, uint16_t block_id, utils::Writer *writer) {
    utils::Writer data_buffer{};
    DynBufferGuard data_guard{&data_buffer};
    CompileError err = CompileError::Ok;

    uint8_t i = 0;
    uint8_t string_i = 0;
    for (;; ++i) {
        if (!blockIsSet(*this, i)) {
            if ((err = dynWriteInt<uint16_t>(&data_buffer, 0)) != CompileError::Ok) return err;
            if (i == 15) break;
            continue;
        }

        const lex::Token string_token = strings[string_i];
        std::string_view slice = string_token.slice(compiler->source);
        size_t column = string_token.calculateColumn(compiler->source, 8, std::nullopt);
        code_pages::SupportedCodePage code_page =
            compiler->input_code_pages->getForToken(string_token);
        literals::SourceBytes bytes{slice, code_page};
        literals::StringParseOptions options;
        options.start_column = column;
        options.diagnostics = errContext(compiler, string_token);
        options.output_code_page = compiler->output_code_pages->getForToken(string_token);
        std::u16string utf16_string;
        if (literals::parseQuotedStringAsWideString(bytes, options, utf16_string) !=
            literals::AllocatorError::Ok) {
            return CompileError::OutOfMemory;
        }

        std::u16string_view trimmed_string = trimEndZeros(trimToDoubleNUL(utf16_string));

        uint16_t string_len_in_utf16_code_units =
            static_cast<uint16_t>(trimmed_string.size());
        if (compiler->null_terminate_string_table_strings) {
            string_len_in_utf16_code_units += 1;
        }
        if ((err = dynWriteInt<uint16_t>(&data_buffer, string_len_in_utf16_code_units)) !=
            CompileError::Ok) return err;
        if ((err = writeUtf16Units(&data_buffer, trimmed_string, false)) != CompileError::Ok) {
            return err;
        }
        if (compiler->null_terminate_string_table_strings) {
            if ((err = dynWriteInt<uint16_t>(&data_buffer, 0)) != CompileError::Ok) return err;
        }

        if (i == 15) break;
        string_i += 1;
    }

    uint32_t data_size = static_cast<uint32_t>(data_buffer.pos);
    Compiler::ResourceHeader header{};
    ResourceHeaderGuard header_guard{&header};
    header.name_value = res::NameOrOrdinal(block_id);
    header.type_value = res::NameOrOrdinal(static_cast<uint16_t>(res::RT::STRING));
    header.memory_flags = memory_flags;
    header.language = language;
    header.version = version;
    header.characteristics = characteristics;
    header.data_size = data_size;

    err = header.writeAssertNoOverflow(writer);
    if (err != CompileError::Ok) return err;
    utils::Reader data_fbs = utils::Reader::fixed(dynWritten(data_buffer));
    return Compiler::writeResourceData(writer, &data_fbs, data_size);
}

void StringTable::deinit() {
    for (auto &entry : blocks) {
        entry.second.strings.clear();
    }
    blocks.clear();
}

StringTable::SetError StringTable::set(
    uint16_t id, lex::Token string_token, ast::Node *node, std::string_view source,
    const ast::CodePageLookup *code_page_lookup, uint32_t version,
    uint32_t characteristics) {
    uint16_t block_id = static_cast<uint16_t>((id / 16) + 1);
    uint8_t string_index = static_cast<uint8_t>(id & 0xF);

    Block *block = nullptr;
    for (auto &entry : blocks) {
        if (entry.first == block_id) {
            block = &entry.second;
            break;
        }
    }
    if (block == nullptr) {
        Block new_block{};
        new_block.version = version;
        new_block.characteristics = characteristics;
        ast::Node::StringTable *string_table =
            node->cast<ast::Node::Id::string_table>();
        new_block.applyAttributes(string_table, source, code_page_lookup);
        blocks.emplace_back(block_id, std::move(new_block));
        block = &blocks.back().second;
    } else {
        if (blockIsSet(*block, string_index)) {
            return SetError::StringAlreadyDefined;
        }
    }

    std::optional<uint8_t> insertion_index = blockGetInsertionIndex(*block, string_index);
    if (insertion_index.has_value()) {
        block->strings.insert(block->strings.begin() + *insertion_index, string_token);
    } else {
        block->strings.push_back(string_token);
    }
    block->set_indexes = static_cast<uint16_t>(
        block->set_indexes | (static_cast<uint16_t>(1u) << string_index));
    return SetError::Ok;
}

std::optional<lex::Token> StringTable::get(uint16_t id) const {
    uint16_t block_id = static_cast<uint16_t>((id / 16) + 1);
    uint8_t string_index = static_cast<uint8_t>(id & 0xF);
    const Block *block = nullptr;
    for (const auto &entry : blocks) {
        if (entry.first == block_id) {
            block = &entry.second;
            break;
        }
    }
    if (block == nullptr) return std::nullopt;
    std::optional<uint8_t> token_index = blockGetTokenIndex(*block, string_index);
    if (!token_index.has_value()) return std::nullopt;
    assert(*token_index < block->strings.size());
    return block->strings[*token_index];
}

CompileError StringTable::dump() const {
    for (const auto &entry : blocks) {
        std::fprintf(stderr, "block: %u\n", static_cast<unsigned>(entry.first));
        size_t string_index = 0;
        for (uint8_t bit_index = 0; bit_index < 16; bit_index++) {
            if (!blockIsSet(entry.second, bit_index)) continue;
            const lex::Token token = entry.second.strings[string_index];
            std::fprintf(stderr, "%u: [%zu] Token{ .id = %d, .start = %zu, .end = %zu, .line_number = %zu }\n",
                static_cast<unsigned>(bit_index), string_index,
                static_cast<int>(token.id), token.start, token.end, token.line_number);
            string_index += 1;
        }
    }
    return CompileError::Ok;
}

void StringTablesByLanguage::deinit() {
    for (auto &entry : tables) {
        entry.second.deinit();
    }
    tables.clear();
}

StringTable::SetError StringTablesByLanguage::set(
    res::Language language, uint16_t id, lex::Token string_token, ast::Node *node,
    std::string_view source, const ast::CodePageLookup *code_page_lookup,
    uint32_t version, uint32_t characteristics) {
    for (auto &entry : tables) {
        if (languageEqual(entry.first, language)) {
            return entry.second.set(id, string_token, node, source, code_page_lookup,
                version, characteristics);
        }
    }
    tables.emplace_back(language, StringTable{});
    return tables.back().second.set(id, string_token, node, source, code_page_lookup,
        version, characteristics);
}

Compiler::Data::Data() : tag(DataType::number), number{0, false} {}

Compiler::Data::~Data() {
    deinit();
}

void Compiler::Data::deinit() {
    switch (tag) {
    case DataType::wide_string:
        wide_string.~basic_string();
        break;
    case DataType::ascii_string:
        ascii_string.~basic_string();
        break;
    case DataType::number:
        break;
    }
    tag = DataType::number;
    number.value = 0;
    number.is_long = false;
}

utils::Writer::Error Compiler::Data::write(utils::Writer *writer) const {
    switch (tag) {
    case DataType::number:
        if (!number.is_long) {
            CompileError err = dynWriteInt<uint16_t>(writer, number.asWord());
            return err == CompileError::Ok ? utils::Writer::Error::Ok : utils::Writer::Error::WriteFailed;
        } else {
            CompileError err = dynWriteInt<uint32_t>(writer, number.value);
            return err == CompileError::Ok ? utils::Writer::Error::Ok : utils::Writer::Error::WriteFailed;
        }
    case DataType::ascii_string: {
        CompileError err = dynWriteAll(writer, ascii_string);
        return err == CompileError::Ok ? utils::Writer::Error::Ok : utils::Writer::Error::WriteFailed;
    }
    case DataType::wide_string: {
        for (char16_t unit : wide_string) {
            CompileError err = dynWriteInt<uint16_t>(writer, static_cast<uint16_t>(unit));
            if (err != CompileError::Ok) return utils::Writer::Error::WriteFailed;
        }
        return utils::Writer::Error::Ok;
    }
    }
    return utils::Writer::Error::WriteFailed;
}

Compiler::FlagsNumber Compiler::FlagsNumber::evaluateOperator(
    FlagsNumber lhs, uint8_t operator_char, FlagsNumber rhs) {
    uint32_t result = 0;
    switch (operator_char) {
    case '-': result = lhs.value - rhs.value; break;
    case '+': result = lhs.value + rhs.value; break;
    case '|': result = lhs.value | rhs.value; break;
    case '&': result = lhs.value & rhs.value; break;
    default:
        assert(false);
        break;
    }
    FlagsNumber out;
    out.value = result;
    out.not_mask = lhs.not_mask & rhs.not_mask;
    return out;
}

uint32_t Compiler::FlagsNumber::applyNotMask() const {
    return value & not_mask;
}

Compiler::ResourceHeader::InitError Compiler::ResourceHeader::init(
    literals::SourceBytes id_bytes, literals::SourceBytes type_bytes,
    uint32_t data_size, res::Language language, uint32_t version,
    uint32_t characteristics, ResourceHeader &out) {
    res::NameOrOrdinal type_value;
    rc::ResourceType resource_type = rc::fromString(type_bytes);
    std::optional<res::RT> rt_constant = res::fromResource(resource_type);
    if (rt_constant.has_value()) {
        type_value = res::NameOrOrdinal(static_cast<uint16_t>(*rt_constant));
    } else {
        if (res::NameOrOrdinal::fromString(type_bytes, type_value) !=
            res::AllocatorError::Ok) {
            return InitError::OutOfMemory;
        }
    }
    if (type_value.tag == res::NameOrOrdinal::Tag::name) {
        res::NameOrOrdinal non_ascii;
        if (res::NameOrOrdinal::maybeNonAsciiOrdinalFromString(type_bytes, non_ascii)) {
            return InitError::TypeNonAsciiOrdinal;
        }
    }

    res::NameOrOrdinal name_value;
    if (res::NameOrOrdinal::fromString(id_bytes, name_value) !=
        res::AllocatorError::Ok) {
        return InitError::OutOfMemory;
    }
    if (name_value.tag == res::NameOrOrdinal::Tag::name) {
        res::NameOrOrdinal non_ascii;
        if (res::NameOrOrdinal::maybeNonAsciiOrdinalFromString(id_bytes, non_ascii)) {
            return InitError::IdNonAsciiOrdinal;
        }
    }

    std::optional<res::RT> predefined_resource_type = type_value.predefinedResourceType();
    out.name_value = std::move(name_value);
    out.type_value = std::move(type_value);
    out.data_size = data_size;
    out.memory_flags = res::MemoryFlags::defaults(predefined_resource_type);
    out.language = language;
    out.version = version;
    out.characteristics = characteristics;
    out.data_version = 0;
    return InitError::Ok;
}

void Compiler::ResourceHeader::deinit() {
    name_value.deinit();
    type_value.deinit();
}

Compiler::ResourceHeader::CalcSizeError Compiler::ResourceHeader::calcSize(
    SizeInfo &out) const {
    uint64_t header_size = 8;
    uint64_t name_len = name_value.byteLen();
    if (name_len > UINT32_MAX) return CalcSizeError::Overflow;
    header_size += name_len;
    if (header_size > UINT32_MAX) return CalcSizeError::Overflow;
    uint64_t type_len = type_value.byteLen();
    if (type_len > UINT32_MAX) return CalcSizeError::Overflow;
    header_size += type_len;
    if (header_size > UINT32_MAX) return CalcSizeError::Overflow;
    uint8_t padding_after_name = numPaddingBytesNeeded(static_cast<uint32_t>(header_size));
    header_size += padding_after_name;
    if (header_size > UINT32_MAX) return CalcSizeError::Overflow;
    header_size += 16;
    if (header_size > UINT32_MAX) return CalcSizeError::Overflow;
    out.bytes = static_cast<uint32_t>(header_size);
    out.padding_after_name = padding_after_name;
    return CalcSizeError::Ok;
}

CompileError Compiler::ResourceHeader::writeAssertNoOverflow(utils::Writer *writer) const {
    SizeInfo size_info;
    if (calcSize(size_info) != CalcSizeError::Ok) {
        assert(false);
        return CompileError::Overflow;
    }
    return writeSizeInfo(writer, size_info);
}

CompileError Compiler::ResourceHeader::write(
    utils::Writer *writer, errors::DiagnosticsContext err_ctx) const {
    SizeInfo size_info;
    if (calcSize(size_info) != CalcSizeError::Ok) {
        errors::ErrorDetails details;
        details.err = errors::ErrorDetails::Error::resource_data_size_exceeds_max;
        details.code_page = err_ctx.code_page;
        details.token = err_ctx.token;
        if (err_ctx.diagnostics->append(details) != errors::AllocatorError::Ok) {
            return CompileError::OutOfMemory;
        }
        return CompileError::CompileFailed;
    }
    return writeSizeInfo(writer, size_info);
}

CompileError Compiler::ResourceHeader::writeSizeInfo(
    utils::Writer *writer, SizeInfo size_info) const {
    CompileError err = CompileError::Ok;
    if ((err = safeWriteInt<uint32_t>(writer, data_size)) != CompileError::Ok) return err;
    if ((err = safeWriteInt<uint32_t>(writer, size_info.bytes)) != CompileError::Ok) return err;
    if (type_value.write(writer) != utils::Writer::Error::Ok) return CompileError::WriteFailed;
    if (name_value.write(writer) != utils::Writer::Error::Ok) return CompileError::WriteFailed;
    for (uint8_t i = 0; i < size_info.padding_after_name; i++) {
        if ((err = safeWriteInt<uint8_t>(writer, 0)) != CompileError::Ok) return err;
    }
    if ((err = safeWriteInt<uint32_t>(writer, data_version)) != CompileError::Ok) return err;
    if ((err = safeWriteInt<uint16_t>(writer, memory_flags.value)) != CompileError::Ok) return err;
    if ((err = safeWriteInt<uint16_t>(writer, language.asInt())) != CompileError::Ok) return err;
    if ((err = safeWriteInt<uint32_t>(writer, version)) != CompileError::Ok) return err;
    if ((err = safeWriteInt<uint32_t>(writer, characteristics)) != CompileError::Ok) return err;
    return CompileError::Ok;
}

std::optional<res::RT> Compiler::ResourceHeader::predefinedResourceType() const {
    return type_value.predefinedResourceType();
}

void Compiler::ResourceHeader::applyMemoryFlags(
    const std::vector<lex::Token> &tokens, std::string_view source) {
    applyToMemoryFlags(&memory_flags, tokens, source);
}

void Compiler::ResourceHeader::applyOptionalStatements(
    const std::vector<ast::Node *> &statements, std::string_view source,
    const ast::CodePageLookup *code_page_lookup) {
    applyToOptionalStatements(&language, &version, &characteristics, statements,
        source, code_page_lookup);
}

static errors::ErrorDetails::IconDirContext iconDirContext(
    ico::ImageType image_type, ico::ImageFormat format, uint16_t index,
    ico::BitmapHeader::Version bitmap_version = ico::BitmapHeader::Version::unknown) {
    errors::ErrorDetails::IconDirContext ctx;
    ctx.icon_type = image_type == ico::ImageType::icon
        ? errors::ErrorDetails::IconDirContext::IconType::icon
        : errors::ErrorDetails::IconDirContext::IconType::cursor;
    ctx.icon_format = format;
    ctx.index = index;
    ctx.bitmap_version = bitmap_version;
    ctx.padding = 0;
    return ctx;
}

// Reproduces std.mem.writeInt with native_endian.
static std::array<uint8_t, 8> u64NativeBytes(uint64_t value) {
    std::array<uint8_t, 8> bytes{};
    std::memcpy(bytes.data(), &value, 8);
    return bytes;
}

CompileError Compiler::writeRoot(ast::Node::Root *root, utils::Writer *writer) {
    CompileError err = writeEmptyResource(writer);
    if (err != CompileError::Ok) return err;
    for (ast::Node *node : root->body) {
        err = writeNode(node, writer);
        if (err != CompileError::Ok) return err;
    }

    err = state.font_dir.writeResData(this, writer);
    if (err != CompileError::Ok) return err;
    if (state.font_dir.fonts.size() != 0) {
        errors::ErrorDetailsWithoutCodePage details = detailsFor(
            errors::ErrorDetails::Error::result_contains_fontdir, invalidToken());
        details.type = errors::ErrorDetails::Type::hint;
        err = addErrorDetails(this, details);
        if (err != CompileError::Ok) return err;
    }
    for (auto &string_table_entry : state.string_tables.tables) {
        for (auto &block_entry : string_table_entry.second.blocks) {
            err = block_entry.second.writeResData(this, string_table_entry.first,
                block_entry.first, writer);
            if (err != CompileError::Ok) return err;
        }
    }
    return CompileError::Ok;
}

CompileError Compiler::writeNode(ast::Node *node, utils::Writer *writer) {
    switch (node->id) {
    case ast::Node::Id::root:
        assert(false);
        return CompileError::Ok;
    case ast::Node::Id::resource_external:
        return writeResourceExternal(
            reinterpret_cast<ast::Node::ResourceExternal *>(node), writer);
    case ast::Node::Id::resource_raw_data:
        return writeResourceRawData(
            reinterpret_cast<ast::Node::ResourceRawData *>(node), writer);
    case ast::Node::Id::literal:
    case ast::Node::Id::binary_expression:
    case ast::Node::Id::grouped_expression:
    case ast::Node::Id::not_expression:
        assert(false);
        return CompileError::Ok;
    case ast::Node::Id::invalid:
        return CompileError::Ok;
    case ast::Node::Id::accelerators:
        return writeAccelerators(reinterpret_cast<ast::Node::Accelerators *>(node), writer);
    case ast::Node::Id::accelerator:
        assert(false);
        return CompileError::Ok;
    case ast::Node::Id::dialog:
        return writeDialog(reinterpret_cast<ast::Node::Dialog *>(node), writer);
    case ast::Node::Id::control_statement:
        assert(false);
        return CompileError::Ok;
    case ast::Node::Id::toolbar:
        return writeToolbar(reinterpret_cast<ast::Node::Toolbar *>(node), writer);
    case ast::Node::Id::menu:
        return writeMenu(reinterpret_cast<ast::Node::Menu *>(node), writer);
    case ast::Node::Id::menu_item:
    case ast::Node::Id::menu_item_separator:
    case ast::Node::Id::menu_item_ex:
    case ast::Node::Id::popup:
    case ast::Node::Id::popup_ex:
        assert(false);
        return CompileError::Ok;
    case ast::Node::Id::version_info:
        return writeVersionInfo(reinterpret_cast<ast::Node::VersionInfo *>(node), writer);
    case ast::Node::Id::version_statement:
    case ast::Node::Id::block:
    case ast::Node::Id::block_value:
    case ast::Node::Id::block_value_value:
        assert(false);
        return CompileError::Ok;
    case ast::Node::Id::string_table:
        return writeStringTable(reinterpret_cast<ast::Node::StringTable *>(node));
    case ast::Node::Id::string_table_string:
        assert(false);
        return CompileError::Ok;
    case ast::Node::Id::language_statement:
        writeLanguageStatement(
            reinterpret_cast<ast::Node::LanguageStatement *>(node));
        return CompileError::Ok;
    case ast::Node::Id::font_statement:
        assert(false);
        return CompileError::Ok;
    case ast::Node::Id::simple_statement:
        writeTopLevelSimpleStatement(
            reinterpret_cast<ast::Node::SimpleStatement *>(node));
        return CompileError::Ok;
    }
    return CompileError::Ok;
}

CompileError Compiler::evaluateFilenameExpression(
    ast::Node *expression_node, std::string &out) {
    out.clear();
    switch (expression_node->id) {
    case ast::Node::Id::literal: {
        ast::Node::Literal *literal_node =
            reinterpret_cast<ast::Node::Literal *>(expression_node);
        switch (literal_node->token.id) {
        case lex::Token::Id::literal:
        case lex::Token::Id::number: {
            std::string_view slice = literal_node->token.slice(source);
            code_pages::SupportedCodePage code_page =
                input_code_pages->getForToken(literal_node->token);
            size_t index = 0;
            while (std::optional<code_pages::Codepoint> codepoint =
                       code_pages::codepointAt(code_page, index, slice)) {
                index += codepoint->byte_len;
                uint32_t c = codepoint->value;
                if (c == code_pages::Codepoint::invalid) {
                    out.append("\xef\xbf\xbd");
                } else {
                    uint8_t utf8_buf[4] = {};
                    std::optional<uint8_t> utf8_len = utils::utf8Encode(c, utf8_buf);
                    assert(utf8_len.has_value());
                    out.append(reinterpret_cast<const char *>(utf8_buf), *utf8_len);
                }
            }
            return CompileError::Ok;
        }
        case lex::Token::Id::quoted_ascii_string:
        case lex::Token::Id::quoted_wide_string: {
            std::string_view slice = literal_node->token.slice(source);
            size_t column = literal_node->token.calculateColumn(source, 8, std::nullopt);
            literals::SourceBytes bytes{slice, input_code_pages->getForToken(literal_node->token)};
            literals::StringParseOptions options;
            options.start_column = column;
            options.diagnostics = errContext(this, literal_node->token);
            options.output_code_page = code_pages::SupportedCodePage::windows1252;
            literals::IterativeStringParser parser =
                literals::IterativeStringParser::init(bytes, options);
            for (;;) {
                std::optional<literals::IterativeStringParser::ParsedCodepoint> parsed;
                if (parser.nextUnchecked(parsed) != literals::AllocatorError::Ok) {
                    return CompileError::OutOfMemory;
                }
                if (!parsed.has_value()) break;
                uint32_t c = parsed->codepoint;
                if (c == code_pages::Codepoint::invalid) {
                    out.append("\xef\xbf\xbd");
                } else {
                    uint8_t codepoint_buf[4] = {};
                    std::optional<uint8_t> len = utils::utf8Encode(c, codepoint_buf);
                    if (len.has_value()) {
                        out.append(reinterpret_cast<const char *>(codepoint_buf), *len);
                    } else {
                        out.append("\xef\xbf\xbd");
                    }
                }
            }
            return CompileError::Ok;
        }
        default:
            assert(false);
            return CompileError::Ok;
        }
    }
    case ast::Node::Id::binary_expression: {
        ast::Node::BinaryExpression *binary_expression_node =
            reinterpret_cast<ast::Node::BinaryExpression *>(expression_node);
        return evaluateFilenameExpression(binary_expression_node->right, out);
    }
    case ast::Node::Id::grouped_expression: {
        ast::Node::GroupedExpression *grouped_expression_node =
            reinterpret_cast<ast::Node::GroupedExpression *>(expression_node);
        return evaluateFilenameExpression(grouped_expression_node->expression, out);
    }
    default:
        assert(false);
        return CompileError::Ok;
    }
}

CompileError Compiler::parseDlgIncludeString(lex::Token token, std::string &out) {
    literals::SourceBytes bytes = sourceBytesForToken(token);
    code_pages::SupportedCodePage output_code_page =
        output_code_pages->getForToken(token);

    std::string buf;
    literals::StringParseOptions options;
    options.start_column = token.calculateColumn(source, 8, std::nullopt);
    options.diagnostics = errContext(this, token);
    options.output_code_page = code_pages::SupportedCodePage::windows1252;
    literals::IterativeStringParser iterative_parser =
        literals::IterativeStringParser::init(bytes, options);

    for (;;) {
        std::optional<literals::IterativeStringParser::ParsedCodepoint> parsed;
        if (iterative_parser.next(parsed) != literals::AllocatorError::Ok) {
            return CompileError::OutOfMemory;
        }
        if (!parsed.has_value()) break;
        uint32_t c = parsed->codepoint;
        switch (iterative_parser.declared_string_type) {
        case literals::StringType::wide: {
            std::optional<uint8_t> best_fit = windows1252::bestFitFromCodepoint(c);
            if (best_fit.has_value()) {
                buf.push_back(static_cast<char>(*best_fit));
            } else if (c < 0x10000 || c == code_pages::Codepoint::invalid ||
                       parsed->escaped_surrogate_pair) {
                buf.push_back('?');
            } else {
                buf.append("??");
            }
            break;
        }
        case literals::StringType::ascii: {
            if (parsed->from_escaped_integer) {
                uint8_t truncated = static_cast<uint8_t>(c);
                switch (output_code_page) {
                case code_pages::SupportedCodePage::utf8:
                    if (truncated <= 0x7F) {
                        buf.push_back(static_cast<char>(truncated));
                    } else {
                        buf.push_back('?');
                    }
                    break;
                case code_pages::SupportedCodePage::windows1252:
                    buf.push_back(static_cast<char>(truncated));
                    break;
                }
            } else {
                std::optional<uint8_t> best_fit = windows1252::bestFitFromCodepoint(c);
                if (best_fit.has_value()) {
                    buf.push_back(static_cast<char>(*best_fit));
                } else if (c < 0x10000 || c == code_pages::Codepoint::invalid) {
                    buf.push_back('?');
                } else {
                    buf.append("??");
                }
            }
            break;
        }
        }
    }
    out = std::move(buf);
    return CompileError::Ok;
}

literals::Number Compiler::evaluateNumberExpression(
    ast::Node *expression_node, std::string_view source,
    const ast::CodePageLookup *code_page_lookup) {
    switch (expression_node->id) {
    case ast::Node::Id::literal: {
        ast::Node::Literal *literal_node =
            reinterpret_cast<ast::Node::Literal *>(expression_node);
        assert(literal_node->token.id == lex::Token::Id::number);
        literals::SourceBytes bytes{literal_node->token.slice(source),
            code_page_lookup->getForToken(literal_node->token)};
        return literals::parseNumberLiteral(bytes);
    }
    case ast::Node::Id::binary_expression: {
        ast::Node::BinaryExpression *binary_expression_node =
            reinterpret_cast<ast::Node::BinaryExpression *>(expression_node);
        literals::Number lhs = evaluateNumberExpression(
            binary_expression_node->left, source, code_page_lookup);
        literals::Number rhs = evaluateNumberExpression(
            binary_expression_node->right, source, code_page_lookup);
        uint8_t operator_char = static_cast<uint8_t>(
            binary_expression_node->operator_token.slice(source)[0]);
        return literals::Number::evaluateOperator(lhs, operator_char, rhs);
    }
    case ast::Node::Id::grouped_expression: {
        ast::Node::GroupedExpression *grouped_expression_node =
            reinterpret_cast<ast::Node::GroupedExpression *>(expression_node);
        return evaluateNumberExpression(
            grouped_expression_node->expression, source, code_page_lookup);
    }
    default:
        assert(false);
        return literals::Number{0, false};
    }
}

uint32_t Compiler::evaluateFlagsExpressionWithDefault(
    uint32_t default_value, ast::Node *expression_node, std::string_view source,
    const ast::CodePageLookup *code_page_lookup) {
    FlagsExpressionContext context;
    context.initial_value = default_value;
    FlagsNumber number = evaluateFlagsExpression(
        expression_node, source, code_page_lookup, &context);
    return number.value;
}

Compiler::FlagsNumber Compiler::evaluateFlagsExpression(
    ast::Node *expression_node, std::string_view source,
    const ast::CodePageLookup *code_page_lookup, FlagsExpressionContext *context) {
    switch (expression_node->id) {
    case ast::Node::Id::literal: {
        ast::Node::Literal *literal_node =
            reinterpret_cast<ast::Node::Literal *>(expression_node);
        assert(literal_node->token.id == lex::Token::Id::number);
        literals::SourceBytes bytes{literal_node->token.slice(source),
            code_page_lookup->getForToken(literal_node->token)};
        uint32_t value = literals::parseNumberLiteral(bytes).value;
        if (!context->initial_value_used) {
            context->initial_value_used = true;
            value |= context->initial_value;
        }
        FlagsNumber out;
        out.value = value;
        out.not_mask = 0xFFFFFFFF;
        return out;
    }
    case ast::Node::Id::binary_expression: {
        ast::Node::BinaryExpression *binary_expression_node =
            reinterpret_cast<ast::Node::BinaryExpression *>(expression_node);
        FlagsNumber lhs = evaluateFlagsExpression(
            binary_expression_node->left, source, code_page_lookup, context);
        FlagsNumber rhs = evaluateFlagsExpression(
            binary_expression_node->right, source, code_page_lookup, context);
        uint8_t operator_char = static_cast<uint8_t>(
            binary_expression_node->operator_token.slice(source)[0]);
        FlagsNumber result = FlagsNumber::evaluateOperator(lhs, operator_char, rhs);
        FlagsNumber out;
        out.value = result.applyNotMask();
        out.not_mask = 0xFFFFFFFF;
        return out;
    }
    case ast::Node::Id::grouped_expression: {
        ast::Node::GroupedExpression *grouped_expression_node =
            reinterpret_cast<ast::Node::GroupedExpression *>(expression_node);
        return evaluateFlagsExpression(
            grouped_expression_node->expression, source, code_page_lookup, context);
    }
    case ast::Node::Id::not_expression: {
        ast::Node::NotExpression *not_expression =
            reinterpret_cast<ast::Node::NotExpression *>(expression_node);
        literals::SourceBytes bytes{not_expression->number_token.slice(source),
            code_page_lookup->getForToken(not_expression->number_token)};
        literals::Number not_number = literals::parseNumberLiteral(bytes);
        FlagsNumber out;
        if (!context->initial_value_used) {
            context->initial_value_used = true;
            out.value = context->initial_value & ~not_number.value;
            out.not_mask = 0xFFFFFFFF;
            return out;
        }
        out.value = 0;
        out.not_mask = ~not_number.value;
        return out;
    }
    default:
        assert(false);
        FlagsNumber out;
        out.value = 0;
        out.not_mask = 0xFFFFFFFF;
        return out;
    }
}

CompileError Compiler::evaluateDataExpression(
    ast::Node *expression_node, Data &out) {
    switch (expression_node->id) {
    case ast::Node::Id::literal: {
        ast::Node::Literal *literal_node =
            reinterpret_cast<ast::Node::Literal *>(expression_node);
        switch (literal_node->token.id) {
        case lex::Token::Id::number: {
            literals::Number number = evaluateNumberExpression(
                expression_node, source, input_code_pages);
            out.tag = DataType::number;
            out.number = number;
            return CompileError::Ok;
        }
        case lex::Token::Id::quoted_ascii_string: {
            size_t column = literal_node->token.calculateColumn(source, 8, std::nullopt);
            literals::SourceBytes bytes{literal_node->token.slice(source),
                input_code_pages->getForToken(literal_node->token)};
            literals::StringParseOptions options;
            options.start_column = column;
            options.diagnostics = errContext(this, literal_node->token);
            options.output_code_page =
                output_code_pages->getForToken(literal_node->token);
            new (&out.ascii_string) std::string();
            out.tag = DataType::ascii_string;
            if (literals::parseQuotedAsciiString(bytes, options, out.ascii_string) !=
                literals::AllocatorError::Ok) {
                return CompileError::OutOfMemory;
            }
            return CompileError::Ok;
        }
        case lex::Token::Id::quoted_wide_string: {
            size_t column = literal_node->token.calculateColumn(source, 8, std::nullopt);
            literals::SourceBytes bytes{literal_node->token.slice(source),
                input_code_pages->getForToken(literal_node->token)};
            literals::StringParseOptions options;
            options.start_column = column;
            options.diagnostics = errContext(this, literal_node->token);
            options.output_code_page =
                output_code_pages->getForToken(literal_node->token);
            new (&out.wide_string) std::u16string();
            out.tag = DataType::wide_string;
            if (literals::parseQuotedWideString(bytes, options, out.wide_string) !=
                literals::AllocatorError::Ok) {
                return CompileError::OutOfMemory;
            }
            return CompileError::Ok;
        }
        default:
            assert(false);
            return CompileError::Ok;
        }
    }
    case ast::Node::Id::binary_expression:
    case ast::Node::Id::grouped_expression: {
        literals::Number result = evaluateNumberExpression(
            expression_node, source, input_code_pages);
        out.tag = DataType::number;
        out.number = result;
        return CompileError::Ok;
    }
    default:
        assert(false);
        return CompileError::Ok;
    }
}

CompileError Compiler::writeResourceRawData(
    ast::Node::ResourceRawData *node, utils::Writer *writer) {
    utils::Writer data_buffer{};
    DynBufferGuard data_guard{&data_buffer};
    CompileError err = CompileError::Ok;

    for (ast::Node *expression : node->raw_data) {
        Data data{};
        err = evaluateDataExpression(expression, data);
        if (err != CompileError::Ok) return err;
        utils::Writer::Error write_err = data.write(&data_buffer);
        data.deinit();
        if (write_err != utils::Writer::Error::Ok) return CompileError::WriteFailed;
    }

    if (data_buffer.pos > UINT32_MAX) {
        return addErrorDetailsAndFail(this, detailsFor(
            errors::ErrorDetails::Error::resource_data_size_exceeds_max, node->id));
    }
    uint32_t data_len = static_cast<uint32_t>(data_buffer.pos);
    err = writeResourceHeader(writer, node->id, node->type, data_len,
        node->common_resource_attributes, state.language);
    if (err != CompileError::Ok) return err;

    utils::Reader data_fbs = utils::Reader::fixed(dynWritten(data_buffer));
    return writeResourceData(writer, &data_fbs, data_len);
}

CompileError Compiler::writeResourceHeader(
    utils::Writer *writer, lex::Token id_token, lex::Token type_token,
    uint32_t data_size, const std::vector<lex::Token> &common_resource_attributes,
    res::Language language) {
    ResourceHeader header{};
    ResourceHeaderGuard header_guard{&header};
    ResourceHeaderOptions options;
    options.language = language;
    options.data_size = data_size;
    CompileError err = resourceHeader(id_token, type_token, options, header);
    if (err != CompileError::Ok) return err;
    header.applyMemoryFlags(common_resource_attributes, source);
    return header.write(writer, errContext(this, id_token));
}

CompileError Compiler::writeResourceDataNoPadding(
    utils::Writer *writer, utils::Reader *data_reader, uint32_t data_size) {
    if (data_reader->seek > data_reader->end) return CompileError::UnexpectedEOF;
    size_t available = data_reader->end - data_reader->seek;
    if (data_size > available) return CompileError::UnexpectedEOF;
    if (data_size > 0) {
        const char *ptr = reinterpret_cast<const char *>(data_reader->buffer + data_reader->seek);
        data_reader->seek += data_size;
        if (writer->writeAll(std::string_view(ptr, data_size)) != utils::Writer::Error::Ok) {
            return CompileError::WriteFailed;
        }
    }
    return CompileError::Ok;
}

CompileError Compiler::writeResourceData(
    utils::Writer *writer, utils::Reader *data_reader, uint32_t data_size) {
    CompileError err = writeResourceDataNoPadding(writer, data_reader, data_size);
    if (err != CompileError::Ok) return err;
    return writeDataPadding(writer, data_size);
}

CompileError Compiler::writeDataPadding(utils::Writer *writer, uint32_t data_size) {
    uint8_t n = numPaddingBytesNeeded(data_size);
    const char zeros[3] = {0, 0, 0};
    if (writer->writeAll(std::string_view(zeros, n)) != utils::Writer::Error::Ok) {
        return CompileError::WriteFailed;
    }
    return CompileError::Ok;
}

uint8_t Compiler::numPaddingBytesNeeded(uint32_t data_size) {
    return static_cast<uint8_t>((4u - data_size) % 4u);
}

CompileError Compiler::writeResourceExternal(
    ast::Node::ResourceExternal *node, utils::Writer *writer) {
    ResourceHeader header{};
    ResourceHeaderGuard header_guard{&header};
    CompileError err = resourceHeader(node->id, node->type, ResourceHeaderOptions{}, header);
    if (err != CompileError::Ok) return err;

    std::optional<res::RT> maybe_predefined_type = header.predefinedResourceType();

    if (maybe_predefined_type.has_value() &&
        *maybe_predefined_type == res::RT::DLGINCLUDE) {
        ast::Node::Literal *filename_literal =
            reinterpret_cast<ast::Node::Literal *>(node->filename);
        lex::Token filename_token = filename_literal->token;
        std::string parsed_filename;
        err = parseDlgIncludeString(filename_token, parsed_filename);
        if (err != CompileError::Ok) return err;

        size_t nul_index = parsed_filename.find('\0');
        std::string_view parsed_filename_terminated(parsed_filename.data(),
            nul_index == std::string::npos ? parsed_filename.size() : nul_index);

        header.applyMemoryFlags(node->common_resource_attributes, source);
        header.data_size = static_cast<uint32_t>(parsed_filename_terminated.size() + 1);
        err = header.write(writer, errContext(this, node->id));
        if (err != CompileError::Ok) return err;
        err = safeWriteAll(writer, parsed_filename_terminated);
        if (err != CompileError::Ok) return err;
        err = safeWriteInt<uint8_t>(writer, 0);
        if (err != CompileError::Ok) return err;
        return writeDataPadding(writer, header.data_size);
    }

    std::string filename_utf8;
    err = evaluateFilenameExpression(node->filename, filename_utf8);
    if (err != CompileError::Ok) return err;

    if (hasNullByte(filename_utf8)) {
        errors::ErrorDetailsWithoutCodePage details = detailsFor(
            errors::ErrorDetails::Error::invalid_filename,
            node->filename->getFirstToken());
        details.token_span_end = node->filename->getLastToken();
        details.extra.number = 0;
        return addErrorDetailsAndFail(this, details);
    }

    if (node->filename->id != ast::Node::Id::literal) {
        uint32_t filename_string_index = 0;
        err = putDiagString(this, filename_utf8, filename_string_index);
        if (err != CompileError::Ok) return err;
        errors::ErrorDetailsWithoutCodePage details = detailsFor(
            errors::ErrorDetails::Error::number_expression_as_filename,
            node->filename->getFirstToken());
        details.token_span_end = node->filename->getLastToken();
        details.extra.number = filename_string_index;
        err = addErrorDetails(this, details);
        if (err != CompileError::Ok) return err;
        details = detailsFor(errors::ErrorDetails::Error::number_expression_as_filename,
            node->filename->getFirstToken());
        details.type = errors::ErrorDetails::Type::note;
        details.token_span_end = node->filename->getLastToken();
        details.print_source_line = false;
        details.extra.number = filename_string_index;
        return addErrorDetailsAndFail(this, details);
    }
    lex::Token filename_token = node->filename->getFirstToken();

    SearchFileResult file_result = searchForFile(this, filename_utf8);
    if (!file_result.ok) {
        uint32_t filename_string_index = 0;
        err = putDiagString(this, filename_utf8, filename_string_index);
        if (err != CompileError::Ok) return err;
        errors::ErrorDetailsWithoutCodePage details = detailsFor(
            errors::ErrorDetails::Error::file_open_error, filename_token);
        errors::ErrorDetails::FileOpenError file_open_error;
        file_open_error.err = errors::ErrorDetails::FileOpenError::enumFromError(file_result.err);
        file_open_error.filename_string_index = filename_string_index;
        details.extra.file_open_error = file_open_error;
        return addErrorDetailsAndFail(this, details);
    }
    const std::vector<uint8_t> &file_bytes = file_result.bytes;
    uint64_t file_size = file_bytes.size();
    utils::Reader reader = utils::Reader::fixed(file_bytes.empty()
        ? std::string_view()
        : std::string_view(reinterpret_cast<const char *>(file_bytes.data()), file_bytes.size()));

    if (maybe_predefined_type.has_value()) {
        switch (*maybe_predefined_type) {
        case res::RT::GROUP_ICON:
        case res::RT::GROUP_CURSOR: {
            if (ani::isAnimatedIcon(&reader)) {
                res::RT new_predefined_type = *maybe_predefined_type == res::RT::GROUP_ICON
                    ? res::RT::ANIICON : res::RT::ANICURSOR;
                assert(header.type_value.tag == res::NameOrOrdinal::Tag::ordinal);
                header.type_value.ordinal = static_cast<uint16_t>(new_predefined_type);
                header.memory_flags = res::MemoryFlags::defaults(new_predefined_type);
                header.applyMemoryFlags(node->common_resource_attributes, source);
                if (file_size > UINT32_MAX) {
                    return addErrorDetailsAndFail(this, detailsFor(
                        errors::ErrorDetails::Error::resource_data_size_exceeds_max, node->id));
                }
                header.data_size = static_cast<uint32_t>(file_size);
                err = header.write(writer, errContext(this, node->id));
                if (err != CompileError::Ok) return err;
                reader.seek = 0;
                return writeResourceData(writer, &reader, header.data_size);
            }

            reader.seek = 0;
            ico::IconDir icon_dir{};
            ico::ReadError icon_err = ico::read(&reader, file_size, icon_dir);
            if (icon_err != ico::ReadError::Ok) {
                if (icon_err == ico::ReadError::OutOfMemory) return CompileError::OutOfMemory;
                return iconReadError(this, icon_err, filename_utf8, filename_token,
                    *maybe_predefined_type);
            }
            IconDirGuard icon_dir_guard{&icon_dir};
            assert(icon_dir.entries.size() <= UINT16_MAX);

            bool res_types_match = *maybe_predefined_type == res::RT::GROUP_ICON
                ? icon_dir.image_type == ico::ImageType::icon
                : icon_dir.image_type == ico::ImageType::cursor;
            if (*maybe_predefined_type != res::RT::GROUP_ICON) {
                assert(*maybe_predefined_type == res::RT::GROUP_CURSOR);
            }
            if (!res_types_match) {
                errors::ErrorDetailsWithoutCodePage details = detailsFor(
                    errors::ErrorDetails::Error::icon_dir_and_resource_type_mismatch,
                    filename_token);
                details.extra.resource = *maybe_predefined_type == res::RT::GROUP_ICON
                    ? rc::ResourceType::icon : rc::ResourceType::cursor;
                return addErrorDetailsAndFail(this, details);
            }

            res::MemoryFlags icon_memory_flags = res::MemoryFlags::defaults(res::RT::ICON);
            applyToMemoryFlags(&icon_memory_flags, node->common_resource_attributes, source);
            applyToGroupMemoryFlags(&header.memory_flags, node->common_resource_attributes, source);

            uint16_t first_icon_id = state.icon_id;
            uint16_t entry_type = *maybe_predefined_type == res::RT::GROUP_ICON
                ? static_cast<uint16_t>(res::RT::ICON)
                : static_cast<uint16_t>(res::RT::CURSOR);
            for (size_t entry_i_usize = 0; entry_i_usize < icon_dir.entries.size();
                 entry_i_usize++) {
                ico::Entry &entry = icon_dir.entries[entry_i_usize];
                uint16_t entry_i = static_cast<uint16_t>(entry_i_usize);
                uint32_t full_data_size = entry.data_size_in_bytes;
                if (icon_dir.image_type == ico::ImageType::cursor) {
                    if (full_data_size > UINT32_MAX - 4) {
                        return addErrorDetailsAndFail(this, detailsFor(
                            errors::ErrorDetails::Error::resource_data_size_exceeds_max,
                            node->id));
                    }
                    full_data_size += 4;
                }

                ResourceHeader image_header{};
                ResourceHeaderGuard image_header_guard{&image_header};
                image_header.type_value = res::NameOrOrdinal(entry_type);
                image_header.name_value = res::NameOrOrdinal(state.icon_id);
                image_header.data_size = full_data_size;
                image_header.memory_flags = icon_memory_flags;
                image_header.language = state.language;
                image_header.version = state.version;
                image_header.characteristics = state.characteristics;
                err = image_header.write(writer, errContext(this, node->id));
                if (err != CompileError::Ok) return err;

                if (icon_dir.image_type == ico::ImageType::cursor) {
                    err = safeWriteInt<uint16_t>(
                        writer, entry.type_specific_data.cursor.hotspot_x);
                    if (err != CompileError::Ok) return err;
                    err = safeWriteInt<uint16_t>(
                        writer, entry.type_specific_data.cursor.hotspot_y);
                    if (err != CompileError::Ok) return err;
                }

                reader.seek = entry.data_offset_from_start_of_file <= reader.end
                    ? entry.data_offset_from_start_of_file : reader.end;
                const uint8_t *header_bytes = nullptr;
                if (reader.takeArray(16, &header_bytes) != utils::Reader::Error::Ok) {
                    return iconReadError(this, ico::ReadError::UnexpectedEOF,
                        filename_utf8, filename_token, *maybe_predefined_type);
                }
                ico::ImageFormat image_format = ico::detect(header_bytes);
                if (!ico::validate(image_format, header_bytes)) {
                    return iconReadError(this, ico::ReadError::InvalidHeader,
                        filename_utf8, filename_token, *maybe_predefined_type);
                }
                switch (image_format) {
                case ico::ImageFormat::riff:
                    switch (icon_dir.image_type) {
                    case ico::ImageType::icon: {
                        errors::ErrorDetailsWithoutCodePage details = detailsFor(
                            errors::ErrorDetails::Error::rc_would_error_on_icon_dir,
                            filename_token);
                        details.type = errors::ErrorDetails::Type::warning;
                        details.extra.icon_dir = iconDirContext(
                            icon_dir.image_type, image_format, entry_i);
                        err = addErrorDetails(this, details);
                        if (err != CompileError::Ok) return err;
                        details = detailsFor(
                            errors::ErrorDetails::Error::rc_would_error_on_icon_dir,
                            filename_token);
                        details.type = errors::ErrorDetails::Type::note;
                        details.print_source_line = false;
                        details.extra.icon_dir = iconDirContext(
                            icon_dir.image_type, image_format, entry_i);
                        err = addErrorDetails(this, details);
                        if (err != CompileError::Ok) return err;
                        break;
                    }
                    case ico::ImageType::cursor: {
                        errors::ErrorDetailsWithoutCodePage details = detailsFor(
                            errors::ErrorDetails::Error::format_not_supported_in_icon_dir,
                            filename_token);
                        details.extra.icon_dir = iconDirContext(
                            icon_dir.image_type, image_format, entry_i);
                        return addErrorDetailsAndFail(this, details);
                    }
                    }
                    break;
                case ico::ImageFormat::png:
                    switch (icon_dir.image_type) {
                    case ico::ImageType::icon:
                        entry.type_specific_data.icon.color_planes = 1;
                        switch (entry.num_colors) {
                        case 2: entry.type_specific_data.icon.bits_per_pixel = 1; break;
                        case 8: entry.type_specific_data.icon.bits_per_pixel = 3; break;
                        case 16: entry.type_specific_data.icon.bits_per_pixel = 4; break;
                        default: break;
                        }
                        break;
                    case ico::ImageType::cursor: {
                        errors::ErrorDetailsWithoutCodePage details = detailsFor(
                            errors::ErrorDetails::Error::rc_would_error_on_icon_dir,
                            filename_token);
                        details.type = errors::ErrorDetails::Type::warning;
                        details.extra.icon_dir = iconDirContext(
                            icon_dir.image_type, image_format, entry_i);
                        err = addErrorDetails(this, details);
                        if (err != CompileError::Ok) return err;
                        break;
                    }
                    }
                    break;
                case ico::ImageFormat::dib: {
                    uint32_t bcSize = utils::readIntLittle<uint32_t>(header_bytes);
                    int32_t bcWidth = static_cast<int32_t>(
                        utils::readIntLittle<uint32_t>(header_bytes + 4));
                    int32_t bcHeight = static_cast<int32_t>(
                        utils::readIntLittle<uint32_t>(header_bytes + 8));
                    uint16_t bcPlanes = utils::readIntLittle<uint16_t>(header_bytes + 12);
                    uint16_t bcBitCount = utils::readIntLittle<uint16_t>(header_bytes + 14);
                    ico::BitmapHeader::Version bitmap_version = ico::get(bcSize);

                    if (bitmap_version == ico::BitmapHeader::Version::win2_0) {
                        errors::ErrorDetailsWithoutCodePage details = detailsFor(
                            errors::ErrorDetails::Error::rc_would_error_on_bitmap_version,
                            filename_token);
                        details.extra.icon_dir = iconDirContext(
                            icon_dir.image_type, image_format, entry_i, bitmap_version);
                        return addErrorDetailsAndFail(this, details);
                    } else if (bitmap_version != ico::BitmapHeader::Version::nt3_1) {
                        errors::ErrorDetailsWithoutCodePage details = detailsFor(
                            errors::ErrorDetails::Error::rc_would_error_on_bitmap_version,
                            filename_token);
                        details.type = errors::ErrorDetails::Type::warning;
                        details.extra.icon_dir = iconDirContext(
                            icon_dir.image_type, image_format, entry_i, bitmap_version);
                        err = addErrorDetails(this, details);
                        if (err != CompileError::Ok) return err;
                    }

                    switch (icon_dir.image_type) {
                    case ico::ImageType::icon:
                        entry.type_specific_data.icon.color_planes = bcPlanes;
                        entry.type_specific_data.icon.bits_per_pixel = bcBitCount;
                        break;
                    case ico::ImageType::cursor:
                        entry.width = static_cast<uint16_t>(bcWidth);
                        entry.height = static_cast<uint16_t>(bcHeight);
                        entry.type_specific_data.cursor.hotspot_x = bcPlanes;
                        entry.type_specific_data.cursor.hotspot_y = bcBitCount;
                        break;
                    }
                    break;
                }
                }

                reader.seek = entry.data_offset_from_start_of_file <= reader.end
                    ? entry.data_offset_from_start_of_file : reader.end;
                err = writeResourceDataNoPadding(
                    writer, &reader, entry.data_size_in_bytes);
                if (err != CompileError::Ok) return err;
                err = writeDataPadding(writer, full_data_size);
                if (err != CompileError::Ok) return err;

                if (state.icon_id == UINT16_MAX) {
                    errors::ErrorDetailsWithoutCodePage details = detailsFor(
                        errors::ErrorDetails::Error::max_icon_ids_exhausted, filename_token);
                    details.print_source_line = false;
                    details.extra.icon_dir = iconDirContext(
                        icon_dir.image_type, image_format, entry_i);
                    err = addErrorDetails(this, details);
                    if (err != CompileError::Ok) return err;
                    details = detailsFor(
                        errors::ErrorDetails::Error::max_icon_ids_exhausted, filename_token);
                    details.type = errors::ErrorDetails::Type::note;
                    details.extra.icon_dir = iconDirContext(
                        icon_dir.image_type, image_format, entry_i);
                    return addErrorDetailsAndFail(this, details);
                }
                state.icon_id += 1;
            }

            header.data_size = icon_dir.getResDataSize();
            err = header.write(writer, errContext(this, node->id));
            if (err != CompileError::Ok) return err;
            if (icon_dir.writeResData(writer, first_icon_id) != utils::Writer::Error::Ok) {
                return CompileError::WriteFailed;
            }
            return writeDataPadding(writer, header.data_size);
        }
        case res::RT::RCDATA:
        case res::RT::HTML:
        case res::RT::MESSAGETABLE:
        case res::RT::DLGINIT:
        case res::RT::PLUGPLAY:
        case res::RT::VXD:
        case res::RT::MANIFEST:
        case res::RT::CURSOR:
        case res::RT::ICON:
        case res::RT::ANICURSOR:
        case res::RT::ANIICON:
        case res::RT::FONTDIR:
            header.applyMemoryFlags(node->common_resource_attributes, source);
            break;
        case res::RT::BITMAP: {
            header.applyMemoryFlags(node->common_resource_attributes, source);
            bmp::BitmapInfo bitmap_info{};
            bmp::ReadError bmp_err = bmp::read(&reader, file_size, bitmap_info);
            if (bmp_err != bmp::ReadError::Ok) {
                uint32_t filename_string_index = 0;
                err = putDiagString(this, filename_utf8, filename_string_index);
                if (err != CompileError::Ok) return err;
                errors::ErrorDetailsWithoutCodePage details = detailsFor(
                    errors::ErrorDetails::Error::bmp_read_error, filename_token);
                errors::ErrorDetails::BitmapReadError bitmap_read_error;
                bitmap_read_error.err =
                    errors::ErrorDetails::BitmapReadError::enumFromError(bmp_err);
                bitmap_read_error.filename_string_index = filename_string_index;
                details.extra.bmp_read_error = bitmap_read_error;
                return addErrorDetailsAndFail(this, details);
            }

            uint64_t actual_palette = bitmap_info.getActualPaletteByteLen();
            uint64_t expected_palette = bitmap_info.getExpectedPaletteByteLen();
            if (actual_palette > expected_palette) {
                uint64_t num_ignored_bytes = actual_palette - expected_palette;
                std::array<uint8_t, 8> number_as_bytes =
                    u64NativeBytes(num_ignored_bytes);
                uint32_t value_string_index = 0;
                err = putDiagString(this, std::string_view(
                    reinterpret_cast<const char *>(number_as_bytes.data()), 8),
                    value_string_index);
                if (err != CompileError::Ok) return err;
                errors::ErrorDetailsWithoutCodePage details = detailsFor(
                    errors::ErrorDetails::Error::bmp_ignored_palette_bytes,
                    filename_token);
                details.type = errors::ErrorDetails::Type::warning;
                details.extra.number = value_string_index;
                err = addErrorDetails(this, details);
                if (err != CompileError::Ok) return err;
            } else if (actual_palette < expected_palette) {
                uint64_t num_padding_bytes = expected_palette - actual_palette;
                std::array<uint8_t, 8> number_as_bytes =
                    u64NativeBytes(num_padding_bytes);
                uint32_t value_string_index = 0;
                err = putDiagString(this, std::string_view(
                    reinterpret_cast<const char *>(number_as_bytes.data()), 8),
                    value_string_index);
                if (err != CompileError::Ok) return err;
                errors::ErrorDetailsWithoutCodePage details = detailsFor(
                    errors::ErrorDetails::Error::bmp_missing_palette_bytes,
                    filename_token);
                details.type = errors::ErrorDetails::Type::err;
                details.extra.number = value_string_index;
                err = addErrorDetails(this, details);
                if (err != CompileError::Ok) return err;
                uint64_t pixel_data_len = bitmap_info.getPixelDataLen(file_size);
                uint32_t miscompiled_bytes_string_index = 0;
                if (pixel_data_len > 0) {
                    uint64_t miscompiled_bytes = pixel_data_len < num_padding_bytes
                        ? pixel_data_len : num_padding_bytes;
                    std::array<uint8_t, 8> bytes2 =
                        u64NativeBytes(miscompiled_bytes);
                    err = putDiagString(this, std::string_view(
                        reinterpret_cast<const char *>(bytes2.data()), 8),
                        miscompiled_bytes_string_index);
                    if (err != CompileError::Ok) return err;
                }
                details = detailsFor(
                    errors::ErrorDetails::Error::rc_would_miscompile_bmp_palette_padding,
                    filename_token);
                details.type = errors::ErrorDetails::Type::note;
                details.print_source_line = false;
                details.extra.number = miscompiled_bytes_string_index;
                return addErrorDetailsAndFail(this, details);
            }

            const uint32_t bmp_bytes_to_write =
                static_cast<uint32_t>(bitmap_info.getExpectedByteLen(file_size));

            header.data_size = bmp_bytes_to_write;
            err = header.write(writer, errContext(this, node->id));
            if (err != CompileError::Ok) return err;
            reader.seek = reader.end < bmp::file_header_len
                ? reader.end : bmp::file_header_len;
            err = writeResourceDataNoPadding(
                writer, &reader, bitmap_info.dib_header_size);
            if (err != CompileError::Ok) return err;
            if (bitmap_info.getBitmasksByteLen() > 0) {
                err = writeResourceDataNoPadding(writer, &reader,
                    bitmap_info.getBitmasksByteLen());
                if (err != CompileError::Ok) return err;
            }
            if (bitmap_info.getExpectedPaletteByteLen() > 0) {
                err = writeResourceDataNoPadding(writer, &reader,
                    static_cast<uint32_t>(bitmap_info.getActualPaletteByteLen()));
                if (err != CompileError::Ok) return err;
            }
            reader.seek = bitmap_info.pixel_data_offset <= reader.end
                ? bitmap_info.pixel_data_offset : reader.end;
            const uint32_t pixel_bytes = static_cast<uint32_t>(
                file_size - bitmap_info.pixel_data_offset);
            err = writeResourceDataNoPadding(writer, &reader, pixel_bytes);
            if (err != CompileError::Ok) return err;
            return writeDataPadding(writer, bmp_bytes_to_write);
        }
        case res::RT::FONT: {
            auto existing = state.font_dir.ids.find(header.name_value.ordinal);
            if (existing != state.font_dir.ids.end()) {
                errors::ErrorDetailsWithoutCodePage details = detailsFor(
                    errors::ErrorDetails::Error::font_id_already_defined, node->id);
                details.type = errors::ErrorDetails::Type::warning;
                details.extra.number = header.name_value.ordinal;
                err = addErrorDetails(this, details);
                if (err != CompileError::Ok) return err;
                details = detailsFor(
                    errors::ErrorDetails::Error::font_id_already_defined, existing->second);
                details.type = errors::ErrorDetails::Type::note;
                details.extra.number = header.name_value.ordinal;
                err = addErrorDetails(this, details);
                if (err != CompileError::Ok) return err;
                return CompileError::Ok;
            }
            header.applyMemoryFlags(node->common_resource_attributes, source);
            if (file_size > UINT32_MAX) {
                return addErrorDetailsAndFail(this, detailsFor(
                    errors::ErrorDetails::Error::resource_data_size_exceeds_max, node->id));
            }
            header.data_size = static_cast<uint32_t>(file_size);
            err = header.write(writer, errContext(this, node->id));
            if (err != CompileError::Ok) return err;

            std::array<uint8_t, 148> font_dir_header_buf{};
            uint32_t populated_len = static_cast<uint32_t>(
                file_bytes.size() < font_dir_header_buf.size()
                    ? file_bytes.size() : font_dir_header_buf.size());
            if (populated_len > 0) {
                std::memcpy(font_dir_header_buf.data(), file_bytes.data(), populated_len);
            }
            err = safeWriteAll(writer, std::string_view(
                reinterpret_cast<const char *>(font_dir_header_buf.data()),
                populated_len));
            if (err != CompileError::Ok) return err;
            reader.seek = populated_len <= reader.end ? populated_len : reader.end;
            err = writeResourceDataNoPadding(
                writer, &reader, header.data_size - populated_len);
            if (err != CompileError::Ok) return err;
            err = writeDataPadding(writer, header.data_size);
            if (err != CompileError::Ok) return err;
            FontDir::Font font{};
            font.id = header.name_value.ordinal;
            font.header_bytes = font_dir_header_buf;
            return state.font_dir.add(std::move(font), node->id);
        }
        case res::RT::ACCELERATOR:
        case res::RT::DIALOG:
        case res::RT::DLGINCLUDE:
        case res::RT::MENU:
        case res::RT::STRING:
        case res::RT::TOOLBAR:
        case res::RT::VERSION:
            assert(false);
            break;
        default:
            assert(false);
            break;
        }
    } else {
        header.applyMemoryFlags(node->common_resource_attributes, source);
    }

    if (file_size > UINT32_MAX) {
        return addErrorDetailsAndFail(this, detailsFor(
            errors::ErrorDetails::Error::resource_data_size_exceeds_max, node->id));
    }
    header.data_size = static_cast<uint32_t>(file_size);
    err = header.write(writer, errContext(this, node->id));
    if (err != CompileError::Ok) return err;
    reader.seek = 0;
    return writeResourceData(writer, &reader, header.data_size);
}

CompileError Compiler::evaluateAcceleratorKeyExpression(
    ast::Node *node, bool is_virt, uint16_t &out) {
    res::ParseAcceleratorKeyStringError err =
        evaluateAcceleratorKeyExpressionRaw(this, node, is_virt, out);
    switch (err) {
    case res::ParseAcceleratorKeyStringError::Ok: return CompileError::Ok;
    case res::ParseAcceleratorKeyStringError::OutOfMemory: return CompileError::OutOfMemory;
    default: return CompileError::CompileFailed;
    }
}

CompileError Compiler::writeAccelerators(
    ast::Node::Accelerators *node, utils::Writer *writer) {
    utils::Writer data_buffer{};
    DynBufferGuard data_guard{&data_buffer};
    CompileError err = writeAcceleratorsData(node, &data_buffer);
    if (err != CompileError::Ok) return err;

    if (data_buffer.pos > UINT32_MAX) {
        return addErrorDetailsAndFail(this, detailsFor(
            errors::ErrorDetails::Error::resource_data_size_exceeds_max, node->id));
    }
    uint32_t data_size = static_cast<uint32_t>(data_buffer.pos);
    ResourceHeader header{};
    ResourceHeaderGuard header_guard{&header};
    ResourceHeaderOptions options;
    options.data_size = data_size;
    err = resourceHeader(node->id, node->type, options, header);
    if (err != CompileError::Ok) return err;

    header.applyMemoryFlags(node->common_resource_attributes, source);
    header.applyOptionalStatements(node->optional_statements, source, input_code_pages);
    err = header.write(writer, errContext(this, node->id));
    if (err != CompileError::Ok) return err;

    utils::Reader data_fbs = utils::Reader::fixed(dynWritten(data_buffer));
    return writeResourceData(writer, &data_fbs, data_size);
}

CompileError Compiler::writeAcceleratorsData(
    ast::Node::Accelerators *node, utils::Writer *data_writer) {
    CompileError err = CompileError::Ok;
    for (size_t i = 0; i < node->accelerators.size(); i++) {
        ast::Node *accel_node = node->accelerators[i];
        ast::Node::Accelerator *accelerator =
            reinterpret_cast<ast::Node::Accelerator *>(accel_node);
        res::AcceleratorModifiers modifiers{};
        for (lex::Token type_or_option : accelerator->type_and_options) {
            rc::AcceleratorTypeAndOptions modifier =
                mapGet(rc::AcceleratorTypeAndOptions_map, type_or_option.slice(source));
            modifiers.apply(modifier);
        }
        if ((modifiers.isSet(rc::AcceleratorTypeAndOptions::control) ||
             modifiers.isSet(rc::AcceleratorTypeAndOptions::shift)) &&
            !modifiers.isSet(rc::AcceleratorTypeAndOptions::virtkey)) {
            errors::ErrorDetailsWithoutCodePage details = detailsFor(
                errors::ErrorDetails::Error::accelerator_shift_or_control_without_virtkey,
                accelerator->type_and_options[0]);
            details.type = errors::ErrorDetails::Type::warning;
            details.token_span_end = accelerator->type_and_options.back();
            err = addErrorDetails(this, details);
            if (err != CompileError::Ok) return err;
        }
        if (accelerator->event->isNumberExpression() &&
            !modifiers.explicit_ascii_or_virtkey) {
            errors::ErrorDetailsWithoutCodePage details = detailsFor(
                errors::ErrorDetails::Error::accelerator_type_required,
                accelerator->event->getFirstToken());
            details.token_span_end = accelerator->event->getLastToken();
            return addErrorDetailsAndFail(this, details);
        }
        uint16_t key = 0;
        res::ParseAcceleratorKeyStringError key_err = evaluateAcceleratorKeyExpressionRaw(
            this, accelerator->event,
            modifiers.isSet(rc::AcceleratorTypeAndOptions::virtkey), key);
        if (key_err != res::ParseAcceleratorKeyStringError::Ok) {
            if (key_err == res::ParseAcceleratorKeyStringError::OutOfMemory) {
                return CompileError::OutOfMemory;
            }
            errors::ErrorDetailsWithoutCodePage details = detailsFor(
                errors::ErrorDetails::Error::invalid_accelerator_key,
                accelerator->event->getFirstToken());
            details.token_span_end = accelerator->event->getLastToken();
            errors::ErrorDetails::AcceleratorError accelerator_error;
            accelerator_error.err =
                errors::ErrorDetails::AcceleratorError::enumFromError(key_err);
            accelerator_error.padding = 0;
            details.extra.accelerator_error = accelerator_error;
            return addErrorDetailsAndFail(this, details);
        }
        literals::Number cmd_id = evaluateNumberExpression(
            accelerator->idvalue, source, input_code_pages);

        if (i == node->accelerators.size() - 1) {
            modifiers.markLast();
        }

        if ((err = dynWriteInt<uint8_t>(data_writer, modifiers.value)) != CompileError::Ok) {
            return err;
        }
        if ((err = dynWriteInt<uint8_t>(data_writer, 0)) != CompileError::Ok) return err;
        if ((err = dynWriteInt<uint16_t>(data_writer, key)) != CompileError::Ok) return err;
        if ((err = dynWriteInt<uint16_t>(data_writer, cmd_id.asWord())) != CompileError::Ok) {
            return err;
        }
        if ((err = dynWriteInt<uint16_t>(data_writer, 0)) != CompileError::Ok) return err;
    }
    return CompileError::Ok;
}

CompileError Compiler::writeDialog(
    ast::Node::Dialog *node, utils::Writer *writer) {
    utils::Writer data_buffer{};
    DynBufferGuard data_guard{&data_buffer};
    CompileError err = CompileError::Ok;

    literals::SourceBytes type_bytes{node->type.slice(source),
        input_code_pages->getForToken(node->type)};
    rc::ResourceType resource = rc::fromString(type_bytes);
    assert(resource == rc::ResourceType::dialog || resource == rc::ResourceType::dialogex);

    DialogOptionalStatementValues optional_statement_values{};
    ast::Node::SimpleStatement *last_menu = nullptr;
    ast::Node::SimpleStatement *last_class = nullptr;
    bool last_menu_would_be_forced_ordinal = false;
    bool last_menu_has_digit_as_first_char = false;
    bool last_menu_did_uppercase = false;
    bool last_class_would_be_forced_ordinal = false;

    for (ast::Node *optional_statement : node->optional_statements) {
        switch (optional_statement->id) {
        case ast::Node::Id::simple_statement: {
            ast::Node::SimpleStatement *simple_statement =
                reinterpret_cast<ast::Node::SimpleStatement *>(optional_statement);
            std::optional<rc::OptionalStatements> statement_type = mapLookup(
                rc::OptionalStatements_dialog_map,
                simple_statement->identifier.slice(source));
            if (!statement_type.has_value()) continue;
            switch (*statement_type) {
            case rc::OptionalStatements::style:
            case rc::OptionalStatements::exstyle: {
                uint32_t style = evaluateFlagsExpressionWithDefault(
                    0, simple_statement->value, source, input_code_pages);
                if (*statement_type == rc::OptionalStatements::style) {
                    optional_statement_values.style = style;
                } else {
                    optional_statement_values.exstyle = style;
                }
                break;
            }
            case rc::OptionalStatements::caption: {
                assert(simple_statement->value->id == ast::Node::Id::literal);
                ast::Node::Literal *literal_node =
                    reinterpret_cast<ast::Node::Literal *>(simple_statement->value);
                optional_statement_values.caption = literal_node->token;
                break;
            }
            case rc::OptionalStatements::class_: {
                bool is_duplicate = optional_statement_values.class_.has_value();
                bool forced_ordinal = is_duplicate &&
                    optional_statement_values.class_->tag == res::NameOrOrdinal::Tag::ordinal;
                if (forced_ordinal) {
                    last_class_would_be_forced_ordinal = true;
                }
                if (optional_statement_values.class_.has_value()) {
                    optional_statement_values.class_.reset();
                }
                if (simple_statement->value->isNumberExpression()) {
                    literals::Number class_ordinal = evaluateNumberExpression(
                        simple_statement->value, source, input_code_pages);
                    optional_statement_values.class_ =
                        res::NameOrOrdinal(class_ordinal.asWord());
                } else {
                    assert(simple_statement->value->isStringLiteral());
                    ast::Node::Literal *literal_node =
                        reinterpret_cast<ast::Node::Literal *>(simple_statement->value);
                    std::u16string parsed;
                    err = parseQuotedStringAsWideString(literal_node->token, parsed);
                    if (err != CompileError::Ok) return err;
                    optional_statement_values.class_ =
                        res::NameOrOrdinal(std::move(parsed));
                }
                last_class = simple_statement;
                break;
            }
            case rc::OptionalStatements::menu: {
                bool is_duplicate = optional_statement_values.menu.has_value();
                bool forced_ordinal = is_duplicate &&
                    optional_statement_values.menu->tag == res::NameOrOrdinal::Tag::ordinal;
                if (forced_ordinal) {
                    last_menu_would_be_forced_ordinal = true;
                }
                if (optional_statement_values.menu.has_value()) {
                    optional_statement_values.menu.reset();
                }
                assert(simple_statement->value->id == ast::Node::Id::literal);
                ast::Node::Literal *literal_node =
                    reinterpret_cast<ast::Node::Literal *>(simple_statement->value);
                std::string_view token_slice = literal_node->token.slice(source);
                literals::SourceBytes bytes{token_slice,
                    input_code_pages->getForToken(literal_node->token)};
                res::NameOrOrdinal menu_value;
                if (res::NameOrOrdinal::fromString(bytes, menu_value) !=
                    res::AllocatorError::Ok) {
                    return CompileError::OutOfMemory;
                }
                optional_statement_values.menu.emplace(std::move(menu_value));
                if (optional_statement_values.menu->tag == res::NameOrOrdinal::Tag::name) {
                    res::NameOrOrdinal win32_rc_ordinal;
                    if (res::NameOrOrdinal::maybeNonAsciiOrdinalFromString(
                            bytes, win32_rc_ordinal)) {
                        errors::ErrorDetailsWithoutCodePage details = detailsFor(
                            errors::ErrorDetails::Error::invalid_digit_character_in_ordinal,
                            literal_node->token);
                        details.type = errors::ErrorDetails::Type::err;
                        err = addErrorDetails(this, details);
                        if (err != CompileError::Ok) return err;
                        details = detailsFor(
                            errors::ErrorDetails::Error::win32_non_ascii_ordinal,
                            literal_node->token);
                        details.type = errors::ErrorDetails::Type::note;
                        details.print_source_line = false;
                        details.extra.number = win32_rc_ordinal.ordinal;
                        return addErrorDetailsAndFail(this, details);
                    }
                }
                bool did_uppercase = false;
                size_t codepoint_i = 0;
                while (std::optional<code_pages::Codepoint> codepoint =
                           code_pages::codepointAt(bytes.code_page, codepoint_i, bytes.slice)) {
                    codepoint_i += codepoint->byte_len;
                    uint32_t c = codepoint->value;
                    if (c >= 'a' && c <= 'z') {
                        did_uppercase = true;
                        break;
                    }
                }
                last_menu_did_uppercase = did_uppercase;
                last_menu_has_digit_as_first_char = !token_slice.empty() &&
                    utils::asciiIsDigit(token_slice[0]);
                last_menu = simple_statement;
                break;
            }
            default:
                break;
            }
            break;
        }
        case ast::Node::Id::font_statement: {
            ast::Node::FontStatement *font_node =
                reinterpret_cast<ast::Node::FontStatement *>(optional_statement);
            if (optional_statement_values.font.has_value()) {
                optional_statement_values.font->node = font_node;
            } else {
                FontStatementValues values{};
                values.node = font_node;
                optional_statement_values.font = values;
            }
            if (font_node->weight != nullptr) {
                literals::Number value = evaluateNumberExpression(
                    font_node->weight, source, input_code_pages);
                optional_statement_values.font->weight = value.asWord();
            }
            if (font_node->italic != nullptr) {
                literals::Number value = evaluateNumberExpression(
                    font_node->italic, source, input_code_pages);
                optional_statement_values.font->italic = value.asWord() != 0;
            }
            break;
        }
        default:
            break;
        }
    }

    if (last_class_would_be_forced_ordinal && optional_statement_values.class_.has_value() &&
        optional_statement_values.class_->tag == res::NameOrOrdinal::Tag::name) {
        ast::Node::Literal *literal_node =
            reinterpret_cast<ast::Node::Literal *>(last_class->value);
        uint16_t ordinal_value = res::ForcedOrdinal::fromUtf16Le(
            std::u16string_view(optional_statement_values.class_->name));
        errors::ErrorDetailsWithoutCodePage details = detailsFor(
            errors::ErrorDetails::Error::rc_would_miscompile_dialog_class,
            literal_node->token);
        details.type = errors::ErrorDetails::Type::warning;
        details.extra.number = ordinal_value;
        err = addErrorDetails(this, details);
        if (err != CompileError::Ok) return err;
        details = detailsFor(
            errors::ErrorDetails::Error::rc_would_miscompile_dialog_class,
            literal_node->token);
        details.type = errors::ErrorDetails::Type::note;
        details.print_source_line = false;
        details.extra.number = ordinal_value;
        err = addErrorDetails(this, details);
        if (err != CompileError::Ok) return err;
        details = detailsFor(
            errors::ErrorDetails::Error::rc_would_miscompile_dialog_menu_or_class_id_forced_ordinal,
            literal_node->token);
        details.type = errors::ErrorDetails::Type::note;
        details.print_source_line = false;
        details.extra.menu_or_class = errors::ErrorDetails::MenuOrClass::class_;
        err = addErrorDetails(this, details);
        if (err != CompileError::Ok) return err;
    }

    if ((last_menu_would_be_forced_ordinal || last_menu_has_digit_as_first_char) &&
        optional_statement_values.menu.has_value() &&
        optional_statement_values.menu->tag == res::NameOrOrdinal::Tag::name) {
        ast::Node::Literal *literal_node =
            reinterpret_cast<ast::Node::Literal *>(last_menu->value);
        std::string_view token_slice = literal_node->token.slice(source);
        literals::SourceBytes bytes{token_slice,
            input_code_pages->getForToken(literal_node->token)};
        uint16_t ordinal_value = res::ForcedOrdinal::fromBytes(bytes);
        errors::ErrorDetailsWithoutCodePage details = detailsFor(
            errors::ErrorDetails::Error::rc_would_miscompile_dialog_menu_id,
            literal_node->token);
        details.type = errors::ErrorDetails::Type::warning;
        details.extra.number = ordinal_value;
        err = addErrorDetails(this, details);
        if (err != CompileError::Ok) return err;
        details = detailsFor(
            errors::ErrorDetails::Error::rc_would_miscompile_dialog_menu_id,
            literal_node->token);
        details.type = errors::ErrorDetails::Type::note;
        details.print_source_line = false;
        details.extra.number = ordinal_value;
        err = addErrorDetails(this, details);
        if (err != CompileError::Ok) return err;
        if (last_menu_would_be_forced_ordinal) {
            details = detailsFor(
                errors::ErrorDetails::Error::rc_would_miscompile_dialog_menu_or_class_id_forced_ordinal,
                literal_node->token);
            details.type = errors::ErrorDetails::Type::note;
            details.print_source_line = false;
            details.extra.menu_or_class = errors::ErrorDetails::MenuOrClass::menu;
            err = addErrorDetails(this, details);
            if (err != CompileError::Ok) return err;
        } else {
            details = detailsFor(
                errors::ErrorDetails::Error::rc_would_miscompile_dialog_menu_id_starts_with_digit,
                literal_node->token);
            details.type = errors::ErrorDetails::Type::note;
            details.print_source_line = false;
            err = addErrorDetails(this, details);
            if (err != CompileError::Ok) return err;
        }
    }

    if (last_menu_did_uppercase) {
        ast::Node::Literal *literal_node =
            reinterpret_cast<ast::Node::Literal *>(last_menu->value);
        errors::ErrorDetailsWithoutCodePage details = detailsFor(
            errors::ErrorDetails::Error::dialog_menu_id_was_uppercased,
            literal_node->token);
        details.type = errors::ErrorDetails::Type::hint;
        err = addErrorDetails(this, details);
        if (err != CompileError::Ok) return err;
    }

    literals::Number x = evaluateNumberExpression(node->x, source, input_code_pages);
    literals::Number y = evaluateNumberExpression(node->y, source, input_code_pages);
    literals::Number width = evaluateNumberExpression(node->width, source, input_code_pages);
    literals::Number height = evaluateNumberExpression(node->height, source, input_code_pages);

    if (optional_statement_values.font.has_value()) {
        optional_statement_values.style |= res::DS::SETFONT;
    } else {
        optional_statement_values.style &= ~res::DS::SETFONT;
    }
    if (optional_statement_values.caption.has_value()) {
        optional_statement_values.style |= res::WS::CAPTION;
    }

    err = writeDialogHeaderAndStrings(this, node, &data_buffer, resource,
        &optional_statement_values, x, y, width, height);
    if (err != CompileError::Ok) return err;

    std::unordered_map<uint32_t, ast::Node::ControlStatement *> controls_by_id;
    controls_by_id.reserve(node->controls.size());

    for (ast::Node *control_node : node->controls) {
        ast::Node::ControlStatement *control =
            reinterpret_cast<ast::Node::ControlStatement *>(control_node);
        err = writeDialogControl(this, control, &data_buffer, resource,
            static_cast<uint32_t>(data_buffer.pos), &controls_by_id);
        if (err != CompileError::Ok) return err;

        if (data_buffer.pos > UINT32_MAX) {
            errors::ErrorDetailsWithoutCodePage details = detailsFor(
                errors::ErrorDetails::Error::resource_data_size_exceeds_max, node->id);
            err = addErrorDetails(this, details);
            if (err != CompileError::Ok) return err;
            details = detailsFor(
                errors::ErrorDetails::Error::resource_data_size_exceeds_max, control->type);
            details.type = errors::ErrorDetails::Type::note;
            return addErrorDetailsAndFail(this, details);
        }
    }

    uint32_t data_size = static_cast<uint32_t>(data_buffer.pos);
    ResourceHeader header{};
    ResourceHeaderGuard header_guard{&header};
    ResourceHeaderOptions options;
    options.data_size = data_size;
    err = resourceHeader(node->id, node->type, options, header);
    if (err != CompileError::Ok) return err;

    header.applyMemoryFlags(node->common_resource_attributes, source);
    header.applyOptionalStatements(node->optional_statements, source, input_code_pages);
    err = header.write(writer, errContext(this, node->id));
    if (err != CompileError::Ok) return err;

    utils::Reader data_fbs = utils::Reader::fixed(dynWritten(data_buffer));
    return writeResourceData(writer, &data_fbs, data_size);
}

CompileError Compiler::writeToolbar(
    ast::Node::Toolbar *node, utils::Writer *writer) {
    utils::Writer data_buffer{};
    DynBufferGuard data_guard{&data_buffer};
    CompileError err = CompileError::Ok;

    literals::Number button_width =
        evaluateNumberExpression(node->button_width, source, input_code_pages);
    literals::Number button_height =
        evaluateNumberExpression(node->button_height, source, input_code_pages);

    if ((err = dynWriteInt<uint16_t>(&data_buffer, 1)) != CompileError::Ok) return err;
    if ((err = dynWriteInt<uint16_t>(&data_buffer, button_width.asWord())) != CompileError::Ok) {
        return err;
    }
    if ((err = dynWriteInt<uint16_t>(&data_buffer, button_height.asWord())) != CompileError::Ok) {
        return err;
    }
    if ((err = dynWriteInt<uint16_t>(
             &data_buffer, static_cast<uint16_t>(node->buttons.size()))) != CompileError::Ok) {
        return err;
    }

    for (ast::Node *button_or_sep : node->buttons) {
        switch (button_or_sep->id) {
        case ast::Node::Id::literal: {
            ast::Node::Literal *literal =
                reinterpret_cast<ast::Node::Literal *>(button_or_sep);
            assert(literal->token.id == lex::Token::Id::literal);
            if ((err = dynWriteInt<uint16_t>(&data_buffer, 0)) != CompileError::Ok) return err;
            break;
        }
        case ast::Node::Id::simple_statement: {
            ast::Node::SimpleStatement *statement =
                reinterpret_cast<ast::Node::SimpleStatement *>(button_or_sep);
            literals::Number value =
                evaluateNumberExpression(statement->value, source, input_code_pages);
            if ((err = dynWriteInt<uint16_t>(&data_buffer, value.asWord())) != CompileError::Ok) {
                return err;
            }
            break;
        }
        default:
            assert(false);
            break;
        }
    }

    uint32_t data_size = static_cast<uint32_t>(data_buffer.pos);
    ResourceHeader header{};
    ResourceHeaderGuard header_guard{&header};
    ResourceHeaderOptions options;
    options.data_size = data_size;
    err = resourceHeader(node->id, node->type, options, header);
    if (err != CompileError::Ok) return err;

    header.applyMemoryFlags(node->common_resource_attributes, source);
    err = header.write(writer, errContext(this, node->id));
    if (err != CompileError::Ok) return err;

    utils::Reader data_fbs = utils::Reader::fixed(dynWritten(data_buffer));
    return writeResourceData(writer, &data_fbs, data_size);
}

CompileError Compiler::writeDialogFont(
    rc::ResourceType resource, FontStatementValues values, utils::Writer *writer) {
    ast::Node::FontStatement *node = values.node;
    CompileError err = CompileError::Ok;
    literals::Number point_size =
        evaluateNumberExpression(node->point_size, source, input_code_pages);
    if ((err = dynWriteInt<uint16_t>(writer, point_size.asWord())) != CompileError::Ok) {
        return err;
    }
    if (resource == rc::ResourceType::dialogex) {
        if ((err = dynWriteInt<uint16_t>(writer, values.weight)) != CompileError::Ok) {
            return err;
        }
    }
    if (resource == rc::ResourceType::dialogex) {
        if ((err = dynWriteInt<uint8_t>(
                 writer, static_cast<uint8_t>(values.italic ? 1 : 0))) != CompileError::Ok) {
            return err;
        }
    }
    if (node->char_set != nullptr) {
        literals::Number value =
            evaluateNumberExpression(node->char_set, source, input_code_pages);
        if ((err = dynWriteInt<uint8_t>(
                 writer, static_cast<uint8_t>(value.value))) != CompileError::Ok) {
            return err;
        }
    } else if (resource == rc::ResourceType::dialogex) {
        if ((err = dynWriteInt<uint8_t>(writer, 1)) != CompileError::Ok) return err;
    }
    std::u16string typeface;
    err = parseQuotedStringAsWideString(node->typeface, typeface);
    if (err != CompileError::Ok) return err;
    return writeUtf16Units(writer, typeface, true);
}

CompileError Compiler::writeMenu(
    ast::Node::Menu *node, utils::Writer *writer) {
    utils::Writer data_buffer{};
    DynBufferGuard data_guard{&data_buffer};
    literals::SourceBytes type_bytes{node->type.slice(source),
        input_code_pages->getForToken(node->type)};
    rc::ResourceType resource = rc::fromString(type_bytes);
    assert(resource == rc::ResourceType::menu || resource == rc::ResourceType::menuex);

    CompileError err = writeMenuData(node, &data_buffer, resource);
    if (err != CompileError::Ok) return err;

    if (data_buffer.pos > UINT32_MAX) {
        return addErrorDetailsAndFail(this, detailsFor(
            errors::ErrorDetails::Error::resource_data_size_exceeds_max, node->id));
    }
    uint32_t data_size = static_cast<uint32_t>(data_buffer.pos);
    ResourceHeader header{};
    ResourceHeaderGuard header_guard{&header};
    ResourceHeaderOptions options;
    options.data_size = data_size;
    err = resourceHeader(node->id, node->type, options, header);
    if (err != CompileError::Ok) return err;

    header.applyMemoryFlags(node->common_resource_attributes, source);
    header.applyOptionalStatements(node->optional_statements, source, input_code_pages);
    err = header.write(writer, errContext(this, node->id));
    if (err != CompileError::Ok) return err;

    utils::Reader data_fbs = utils::Reader::fixed(dynWritten(data_buffer));
    return writeResourceData(writer, &data_fbs, data_size);
}

CompileError Compiler::writeMenuData(
    ast::Node::Menu *node, utils::Writer *data_writer, rc::ResourceType resource) {
    CompileError err = CompileError::Ok;
    uint16_t version = resource == rc::ResourceType::menu ? 0 : 1;
    if ((err = dynWriteInt<uint16_t>(data_writer, version)) != CompileError::Ok) return err;
    uint16_t header_size = resource == rc::ResourceType::menu ? 0 : 4;
    if ((err = dynWriteInt<uint16_t>(data_writer, header_size)) != CompileError::Ok) return err;

    if (resource == rc::ResourceType::menuex) {
        if (node->help_id != nullptr) {
            literals::Number help_id =
                evaluateNumberExpression(node->help_id, source, input_code_pages);
            if ((err = dynWriteInt<uint32_t>(data_writer, help_id.value)) != CompileError::Ok) {
                return err;
            }
        } else {
            if ((err = dynWriteInt<uint32_t>(data_writer, 0)) != CompileError::Ok) return err;
        }
    }

    for (size_t i = 0; i < node->items.size(); i++) {
        bool is_last = i == node->items.size() - 1;
        err = writeMenuItem(node->items[i], data_writer, is_last);
        if (err != CompileError::Ok) return err;
    }
    return CompileError::Ok;
}

CompileError Compiler::writeMenuItem(
    ast::Node *node, utils::Writer *writer, bool is_last_of_parent) {
    CompileError err = CompileError::Ok;
    switch (node->id) {
    case ast::Node::Id::menu_item_separator: {
        res::MenuItemFlags flags{};
        if (is_last_of_parent) flags.markLast();
        if ((err = dynWriteInt<uint16_t>(writer, flags.value)) != CompileError::Ok) return err;
        if ((err = dynWriteInt<uint16_t>(writer, 0)) != CompileError::Ok) return err;
        if ((err = dynWriteInt<uint16_t>(writer, 0)) != CompileError::Ok) return err;
        return CompileError::Ok;
    }
    case ast::Node::Id::menu_item: {
        ast::Node::MenuItem *menu_item =
            reinterpret_cast<ast::Node::MenuItem *>(node);
        res::MenuItemFlags flags{};
        for (lex::Token option_token : menu_item->option_list) {
            rc::MenuItemOption option =
                mapGet(rc::MenuItemOption_map, option_token.slice(source));
            flags.apply(option);
        }
        if (is_last_of_parent) flags.markLast();
        if ((err = dynWriteInt<uint16_t>(writer, flags.value)) != CompileError::Ok) return err;

        literals::Number result =
            evaluateNumberExpression(menu_item->result, source, input_code_pages);
        if ((err = dynWriteInt<uint16_t>(writer, result.asWord())) != CompileError::Ok) {
            return err;
        }

        std::u16string text;
        err = parseQuotedStringAsWideString(menu_item->text, text);
        if (err != CompileError::Ok) return err;
        return writeUtf16Units(writer, text, true);
    }
    case ast::Node::Id::popup: {
        ast::Node::Popup *popup = reinterpret_cast<ast::Node::Popup *>(node);
        res::MenuItemFlags flags{};
        flags.value = static_cast<uint16_t>(res::MF::POPUP);
        for (lex::Token option_token : popup->option_list) {
            rc::MenuItemOption option =
                mapGet(rc::MenuItemOption_map, option_token.slice(source));
            flags.apply(option);
        }
        if (is_last_of_parent) flags.markLast();
        if ((err = dynWriteInt<uint16_t>(writer, flags.value)) != CompileError::Ok) return err;

        std::u16string text;
        err = parseQuotedStringAsWideString(popup->text, text);
        if (err != CompileError::Ok) return err;
        err = writeUtf16Units(writer, text, true);
        if (err != CompileError::Ok) return err;

        for (size_t i = 0; i < popup->items.size(); i++) {
            bool is_last = i == popup->items.size() - 1;
            err = writeMenuItem(popup->items[i], writer, is_last);
            if (err != CompileError::Ok) return err;
        }
        return CompileError::Ok;
    }
    case ast::Node::Id::menu_item_ex: {
        ast::Node::MenuItemEx *menu_item =
            reinterpret_cast<ast::Node::MenuItemEx *>(node);
        auto writeEx = [&](ast::Node *type_node, ast::Node *state_node,
                           ast::Node *id_node, ast::Node *help_id_node,
                           lex::Token text_token, bool is_popup_ex,
                           std::vector<ast::Node *> *items) -> CompileError {
            if (type_node != nullptr) {
                literals::Number value =
                    evaluateNumberExpression(type_node, source, input_code_pages);
                if ((err = dynWriteInt<uint32_t>(writer, value.value)) != CompileError::Ok) {
                    return err;
                }
            } else {
                if ((err = dynWriteInt<uint32_t>(writer, 0)) != CompileError::Ok) return err;
            }
            if (state_node != nullptr) {
                literals::Number value =
                    evaluateNumberExpression(state_node, source, input_code_pages);
                if ((err = dynWriteInt<uint32_t>(writer, value.value)) != CompileError::Ok) {
                    return err;
                }
            } else {
                if ((err = dynWriteInt<uint32_t>(writer, 0)) != CompileError::Ok) return err;
            }
            if (id_node != nullptr) {
                literals::Number value =
                    evaluateNumberExpression(id_node, source, input_code_pages);
                if ((err = dynWriteInt<uint32_t>(writer, value.value)) != CompileError::Ok) {
                    return err;
                }
            } else {
                if ((err = dynWriteInt<uint32_t>(writer, 0)) != CompileError::Ok) return err;
            }

            uint16_t flags = 0;
            if (is_last_of_parent) {
                flags = static_cast<uint16_t>(flags | static_cast<uint16_t>(res::MF::END));
            }
            if (is_popup_ex) flags = static_cast<uint16_t>(flags | 0x01);
            if ((err = dynWriteInt<uint16_t>(writer, flags)) != CompileError::Ok) return err;

            std::u16string text;
            err = parseQuotedStringAsWideString(text_token, text);
            if (err != CompileError::Ok) return err;
            err = writeUtf16Units(writer, text, true);
            if (err != CompileError::Ok) return err;

            uint32_t relevant_bytes = static_cast<uint32_t>(2 + (text.size() + 1) * 2);
            err = dynEnsure(writer, 3);
            if (err != CompileError::Ok) return err;
            err = writeDataPadding(writer, relevant_bytes);
            if (err != CompileError::Ok) return err;

            if (is_popup_ex) {
                if (help_id_node != nullptr) {
                    literals::Number help_id =
                        evaluateNumberExpression(help_id_node, source, input_code_pages);
                    if ((err = dynWriteInt<uint32_t>(writer, help_id.value)) != CompileError::Ok) {
                        return err;
                    }
                } else {
                    if ((err = dynWriteInt<uint32_t>(writer, 0)) != CompileError::Ok) return err;
                }
                for (size_t i = 0; i < items->size(); i++) {
                    bool is_last = i == items->size() - 1;
                    err = writeMenuItem((*items)[i], writer, is_last);
                    if (err != CompileError::Ok) return err;
                }
            }
            return CompileError::Ok;
        };
        return writeEx(menu_item->type, menu_item->state, menu_item->id, nullptr,
            menu_item->text, false, nullptr);
    }
    case ast::Node::Id::popup_ex: {
        ast::Node::PopupEx *popup = reinterpret_cast<ast::Node::PopupEx *>(node);
        auto writeEx = [&](ast::Node *type_node, ast::Node *state_node,
                           ast::Node *id_node, ast::Node *help_id_node,
                           lex::Token text_token, bool is_popup_ex,
                           std::vector<ast::Node *> *items) -> CompileError {
            if (type_node != nullptr) {
                literals::Number value =
                    evaluateNumberExpression(type_node, source, input_code_pages);
                if ((err = dynWriteInt<uint32_t>(writer, value.value)) != CompileError::Ok) {
                    return err;
                }
            } else {
                if ((err = dynWriteInt<uint32_t>(writer, 0)) != CompileError::Ok) return err;
            }
            if (state_node != nullptr) {
                literals::Number value =
                    evaluateNumberExpression(state_node, source, input_code_pages);
                if ((err = dynWriteInt<uint32_t>(writer, value.value)) != CompileError::Ok) {
                    return err;
                }
            } else {
                if ((err = dynWriteInt<uint32_t>(writer, 0)) != CompileError::Ok) return err;
            }
            if (id_node != nullptr) {
                literals::Number value =
                    evaluateNumberExpression(id_node, source, input_code_pages);
                if ((err = dynWriteInt<uint32_t>(writer, value.value)) != CompileError::Ok) {
                    return err;
                }
            } else {
                if ((err = dynWriteInt<uint32_t>(writer, 0)) != CompileError::Ok) return err;
            }

            uint16_t flags = 0;
            if (is_last_of_parent) {
                flags = static_cast<uint16_t>(flags | static_cast<uint16_t>(res::MF::END));
            }
            if (is_popup_ex) flags = static_cast<uint16_t>(flags | 0x01);
            if ((err = dynWriteInt<uint16_t>(writer, flags)) != CompileError::Ok) return err;

            std::u16string text;
            err = parseQuotedStringAsWideString(text_token, text);
            if (err != CompileError::Ok) return err;
            err = writeUtf16Units(writer, text, true);
            if (err != CompileError::Ok) return err;

            uint32_t relevant_bytes = static_cast<uint32_t>(2 + (text.size() + 1) * 2);
            err = dynEnsure(writer, 3);
            if (err != CompileError::Ok) return err;
            err = writeDataPadding(writer, relevant_bytes);
            if (err != CompileError::Ok) return err;

            if (is_popup_ex) {
                if (help_id_node != nullptr) {
                    literals::Number help_id =
                        evaluateNumberExpression(help_id_node, source, input_code_pages);
                    if ((err = dynWriteInt<uint32_t>(writer, help_id.value)) != CompileError::Ok) {
                        return err;
                    }
                } else {
                    if ((err = dynWriteInt<uint32_t>(writer, 0)) != CompileError::Ok) return err;
                }
                for (size_t i = 0; i < items->size(); i++) {
                    bool is_last = i == items->size() - 1;
                    err = writeMenuItem((*items)[i], writer, is_last);
                    if (err != CompileError::Ok) return err;
                }
            }
            return CompileError::Ok;
        };
        return writeEx(popup->type, popup->state, popup->id, popup->help_id,
            popup->text, true, &popup->items);
    }
    default:
        assert(false);
        return CompileError::Ok;
    }
}

CompileError Compiler::writeVersionInfo(
    ast::Node::VersionInfo *node, utils::Writer *writer) {
    utils::Writer data_buffer{};
    DynBufferGuard data_guard{&data_buffer};
    CompileError err = CompileError::Ok;

    if ((err = dynWriteInt<uint16_t>(&data_buffer, 0)) != CompileError::Ok) return err;
    if ((err = dynWriteInt<uint16_t>(
             &data_buffer, static_cast<uint16_t>(res::FixedFileInfo::byte_len))) != CompileError::Ok) {
        return err;
    }
    if ((err = dynWriteInt<uint16_t>(&data_buffer, res::VersionNode::type_binary)) !=
        CompileError::Ok) return err;
    if ((err = writeUtf16Units(&data_buffer, res::FixedFileInfo::key, true)) !=
        CompileError::Ok) return err;
    if ((err = dynWriteInt<uint16_t>(&data_buffer, 0)) != CompileError::Ok) return err;

    res::FixedFileInfo fixed_file_info{};
    for (ast::Node *fixed_info : node->fixed_info) {
        switch (fixed_info->id) {
        case ast::Node::Id::version_statement: {
            ast::Node::VersionStatement *version_statement =
                reinterpret_cast<ast::Node::VersionStatement *>(fixed_info);
            rc::VersionInfo version_type =
                mapGet(rc::VersionInfo_map, version_statement->type.slice(source));

            switch (version_type) {
            case rc::VersionInfo::file_version:
                fixed_file_info.file_version.parts.fill(0);
                break;
            case rc::VersionInfo::product_version:
                fixed_file_info.product_version.parts.fill(0);
                break;
            default:
                assert(false);
                break;
            }

            for (size_t i = 0; i < version_statement->parts.size(); i++) {
                ast::Node *part = version_statement->parts[i];
                literals::Number part_value =
                    evaluateNumberExpression(part, source, input_code_pages);
                if (part_value.is_long) {
                    errors::ErrorDetails::StatementWithU16Param u16_param =
                        version_type == rc::VersionInfo::file_version
                        ? errors::ErrorDetails::StatementWithU16Param::fileversion
                        : errors::ErrorDetails::StatementWithU16Param::productversion;
                    errors::ErrorDetailsWithoutCodePage details = detailsFor(
                        errors::ErrorDetails::Error::rc_would_error_u16_with_l_suffix,
                        part->getFirstToken());
                    details.type = errors::ErrorDetails::Type::warning;
                    details.token_span_end = part->getLastToken();
                    details.extra.statement_with_u16_param = u16_param;
                    err = addErrorDetails(this, details);
                    if (err != CompileError::Ok) return err;
                    details = detailsFor(
                        errors::ErrorDetails::Error::rc_would_error_u16_with_l_suffix,
                        part->getFirstToken());
                    details.print_source_line = false;
                    details.type = errors::ErrorDetails::Type::note;
                    details.token_span_end = part->getLastToken();
                    details.extra.statement_with_u16_param = u16_param;
                    err = addErrorDetails(this, details);
                    if (err != CompileError::Ok) return err;
                }
                assert(i < 4);
                if (i < 4) {
                    switch (version_type) {
                    case rc::VersionInfo::file_version:
                        fixed_file_info.file_version.parts[i] = part_value.asWord();
                        break;
                    case rc::VersionInfo::product_version:
                        fixed_file_info.product_version.parts[i] = part_value.asWord();
                        break;
                    default:
                        assert(false);
                        break;
                    }
                }
            }
            break;
        }
        case ast::Node::Id::simple_statement: {
            ast::Node::SimpleStatement *statement =
                reinterpret_cast<ast::Node::SimpleStatement *>(fixed_info);
            rc::VersionInfo statement_type =
                mapGet(rc::VersionInfo_map, statement->identifier.slice(source));
            literals::Number value =
                evaluateNumberExpression(statement->value, source, input_code_pages);
            switch (statement_type) {
            case rc::VersionInfo::file_flags_mask:
                fixed_file_info.file_flags_mask = value.value;
                break;
            case rc::VersionInfo::file_flags:
                fixed_file_info.file_flags = value.value;
                break;
            case rc::VersionInfo::file_os:
                fixed_file_info.file_os = value.value;
                break;
            case rc::VersionInfo::file_type:
                fixed_file_info.file_type = value.value;
                break;
            case rc::VersionInfo::file_subtype:
                fixed_file_info.file_subtype = value.value;
                break;
            default:
                assert(false);
                break;
            }
            break;
        }
        default:
            assert(false);
            break;
        }
    }
    if ((err = dynEnsure(&data_buffer, 52)) != CompileError::Ok) return err;
    if (fixed_file_info.write(&data_buffer) != utils::Writer::Error::Ok) {
        return CompileError::WriteFailed;
    }

    for (ast::Node *statement : node->block_statements) {
        bool overflow = false;
        err = writeVersionNode(statement, &data_buffer);
        if (err == CompileError::NoSpaceLeft) {
            overflow = true;
        } else if (err != CompileError::Ok) {
            return err;
        }
        if (overflow || data_buffer.pos > UINT16_MAX) {
            errors::ErrorDetailsWithoutCodePage details = detailsFor(
                errors::ErrorDetails::Error::version_node_size_exceeds_max, node->id);
            err = addErrorDetails(this, details);
            if (err != CompileError::Ok) return err;
            details = detailsFor(
                errors::ErrorDetails::Error::version_node_size_exceeds_max,
                statement->getFirstToken());
            details.type = errors::ErrorDetails::Type::note;
            details.token_span_end = statement->getLastToken();
            return addErrorDetailsAndFail(this, details);
        }
    }

    uint16_t data_size = static_cast<uint16_t>(data_buffer.pos);
    utils::writeIntLittle<uint16_t>(data_buffer.buffer, data_size);

    ResourceHeader header{};
    ResourceHeaderGuard header_guard{&header};
    ResourceHeaderOptions options;
    options.data_size = data_size;
    err = resourceHeader(node->id, node->versioninfo, options, header);
    if (err != CompileError::Ok) return err;

    header.applyMemoryFlags(node->common_resource_attributes, source);
    err = header.write(writer, errContext(this, node->id));
    if (err != CompileError::Ok) return err;

    utils::Reader data_fbs = utils::Reader::fixed(dynWritten(data_buffer));
    return writeResourceData(writer, &data_fbs, data_size);
}

CompileError Compiler::writeVersionNode(
    ast::Node *node, utils::Writer *writer) {
    if (writer->pos > UINT16_MAX) return CompileError::NoSpaceLeft;
    CompileError err = dynEnsure(writer, 3);
    if (err != CompileError::Ok) return err;
    err = writeDataPadding(writer, static_cast<uint32_t>(writer->pos));
    if (err != CompileError::Ok) return err;

    size_t node_and_children_size_offset = writer->pos;
    if ((err = dynWriteInt<uint16_t>(writer, 0)) != CompileError::Ok) return err;
    size_t data_size_offset = writer->pos;
    if ((err = dynWriteInt<uint16_t>(writer, 0)) != CompileError::Ok) return err;
    size_t data_type_offset = writer->pos;
    if ((err = dynWriteInt<uint16_t>(writer, res::VersionNode::type_string)) !=
        CompileError::Ok) return err;

    auto writeBlockData = [&](lex::Token key_token, std::vector<ast::Node *> &values,
                              std::vector<ast::Node *> *children) -> CompileError {
        std::u16string parsed_key;
        err = parseQuotedStringAsWideString(key_token, parsed_key);
        if (err != CompileError::Ok) return err;
        std::u16string_view parsed_key_to_first_null = sliceToNull(parsed_key);
        err = writeUtf16Units(writer, parsed_key_to_first_null, true);
        if (err != CompileError::Ok) return err;

        bool has_number_value = false;
        for (ast::Node *value_value_node_uncasted : values) {
            ast::Node::BlockValueValue *vv =
                reinterpret_cast<ast::Node::BlockValueValue *>(value_value_node_uncasted);
            if (vv->expression->isNumberExpression()) {
                has_number_value = true;
                break;
            }
        }
        size_t values_size = 0;

        if (writer->pos > UINT16_MAX) return CompileError::NoSpaceLeft;
        err = dynEnsure(writer, 3);
        if (err != CompileError::Ok) return err;
        err = writeDataPadding(writer, static_cast<uint32_t>(writer->pos));
        if (err != CompileError::Ok) return err;

        for (size_t i = 0; i < values.size(); i++) {
            ast::Node *value_value_node_uncasted = values[i];
            ast::Node::BlockValueValue *value_value_node =
                reinterpret_cast<ast::Node::BlockValueValue *>(value_value_node_uncasted);
            ast::Node *value_node = value_value_node->expression;
            if (value_node->isNumberExpression()) {
                literals::Number number =
                    evaluateNumberExpression(value_node, source, input_code_pages);
                Data data{};
                data.tag = DataType::number;
                data.number = number;
                utils::Writer::Error write_err = data.write(writer);
                data.deinit();
                if (write_err != utils::Writer::Error::Ok) return CompileError::WriteFailed;
                values_size += number.is_long ? 4 : 2;
            } else {
                assert(value_node->isStringLiteral());
                ast::Node::Literal *literal_node =
                    reinterpret_cast<ast::Node::Literal *>(value_node);
                std::u16string parsed_value;
                err = parseQuotedStringAsWideString(literal_node->token, parsed_value);
                if (err != CompileError::Ok) return err;

                std::u16string_view parsed_to_first_null = sliceToNull(parsed_value);
                err = writeUtf16Units(writer, parsed_to_first_null, false);
                if (err != CompileError::Ok) return err;
                size_t value_size = parsed_to_first_null.size();
                if (has_number_value) value_size *= 2;
                values_size += value_size;
                bool is_last = i == values.size() - 1;
                bool is_empty = parsed_to_first_null.empty();
                bool is_only = values.size() == 1;
                if ((!is_empty || !is_only) &&
                    (is_last || value_value_node->trailing_comma)) {
                    if ((err = dynWriteInt<uint16_t>(writer, 0)) != CompileError::Ok) {
                        return err;
                    }
                    values_size += has_number_value ? 2 : 1;
                }
            }
        }
        utils::writeIntLittle<uint16_t>(
            writer->buffer + data_size_offset, static_cast<uint16_t>(values_size));
        if (has_number_value) {
            utils::writeIntLittle<uint16_t>(
                writer->buffer + data_type_offset, res::VersionNode::type_binary);
        }
        if (children != nullptr) {
            for (ast::Node *child : *children) {
                err = writeVersionNode(child, writer);
                if (err != CompileError::Ok) return err;
            }
        }
        return CompileError::Ok;
    };

    switch (node->id) {
    case ast::Node::Id::block: {
        ast::Node::Block *block = reinterpret_cast<ast::Node::Block *>(node);
        err = writeBlockData(block->key, block->values, &block->children);
        if (err != CompileError::Ok) return err;
        break;
    }
    case ast::Node::Id::block_value: {
        ast::Node::BlockValue *block_value =
            reinterpret_cast<ast::Node::BlockValue *>(node);
        err = writeBlockData(block_value->key, block_value->values, nullptr);
        if (err != CompileError::Ok) return err;
        break;
    }
    default:
        assert(false);
        return CompileError::Ok;
    }

    size_t node_and_children_size = writer->pos - node_and_children_size_offset;
    utils::writeIntLittle<uint16_t>(
        writer->buffer + node_and_children_size_offset,
        static_cast<uint16_t>(node_and_children_size));
    return CompileError::Ok;
}

CompileError Compiler::writeStringTable(ast::Node::StringTable *node) {
    std::optional<res::Language> maybe_language = getLanguageFromOptionalStatements(
        node->optional_statements, source, input_code_pages);
    res::Language language = maybe_language.has_value() ? *maybe_language : state.language;

    CompileError err = CompileError::Ok;
    for (ast::Node *string_node : node->strings) {
        ast::Node::StringTableString *string =
            reinterpret_cast<ast::Node::StringTableString *>(string_node);
        Data string_id_data{};
        err = evaluateDataExpression(string->id, string_id_data);
        if (err != CompileError::Ok) return err;
        uint16_t string_id = string_id_data.number.asWord();
        string_id_data.deinit();

        StringTable::SetError set_err = state.string_tables.set(
            language, string_id, string->string, &node->base, source,
            input_code_pages, state.version, state.characteristics);
        switch (set_err) {
        case StringTable::SetError::StringAlreadyDefined: {
            errors::ErrorDetailsWithoutCodePage details = detailsFor(
                errors::ErrorDetails::Error::string_already_defined, string->string);
            errors::ErrorDetails::StringAndLanguage string_and_language;
            string_and_language.id = string_id;
            string_and_language.language = language;
            details.extra.string_and_language = string_and_language;
            err = addErrorDetails(this, details);
            if (err != CompileError::Ok) return err;
            std::optional<lex::Token> existing_definition;
            for (auto &table_entry : state.string_tables.tables) {
                if (!languageEqual(table_entry.first, language)) continue;
                existing_definition = table_entry.second.get(string_id);
                break;
            }
            assert(existing_definition.has_value());
            details = detailsFor(
                errors::ErrorDetails::Error::string_already_defined, *existing_definition);
            details.type = errors::ErrorDetails::Type::note;
            details.extra.string_and_language = string_and_language;
            return addErrorDetailsAndFail(this, details);
        }
        case StringTable::SetError::OutOfMemory:
            return CompileError::OutOfMemory;
        case StringTable::SetError::Ok:
            break;
        }
    }
    return CompileError::Ok;
}

void Compiler::writeLanguageStatement(ast::Node::LanguageStatement *node) {
    literals::Number primary = evaluateNumberExpression(
        node->primary_language_id, source, input_code_pages);
    literals::Number sublanguage = evaluateNumberExpression(
        node->sublanguage_id, source, input_code_pages);
    state.language.primary_language_id = static_cast<uint16_t>(primary.value);
    state.language.sublanguage_id = static_cast<uint16_t>(sublanguage.value);
}

void Compiler::writeTopLevelSimpleStatement(ast::Node::SimpleStatement *node) {
    literals::Number value =
        evaluateNumberExpression(node->value, source, input_code_pages);
    rc::TopLevelKeywords statement_type =
        mapGet(rc::TopLevelKeywords_map, node->identifier.slice(source));
    switch (statement_type) {
    case rc::TopLevelKeywords::characteristics:
        state.characteristics = value.value;
        break;
    case rc::TopLevelKeywords::version:
        state.version = value.value;
        break;
    default:
        assert(false);
        break;
    }
}

CompileError Compiler::resourceHeader(
    lex::Token id_token, lex::Token type_token, ResourceHeaderOptions options,
    ResourceHeader &out) {
    literals::SourceBytes id_bytes = sourceBytesForToken(id_token);
    literals::SourceBytes type_bytes = sourceBytesForToken(type_token);
    ResourceHeader::InitError init_err = ResourceHeader::init(
        id_bytes, type_bytes, options.data_size,
        options.language.has_value() ? *options.language : state.language,
        state.version, state.characteristics, out);
    switch (init_err) {
    case ResourceHeader::InitError::Ok:
        return CompileError::Ok;
    case ResourceHeader::InitError::OutOfMemory:
        return CompileError::OutOfMemory;
    case ResourceHeader::InitError::TypeNonAsciiOrdinal: {
        res::NameOrOrdinal win32_rc_ordinal;
        bool has_non_ascii = res::NameOrOrdinal::maybeNonAsciiOrdinalFromString(
            type_bytes, win32_rc_ordinal);
        assert(has_non_ascii);
        (void)has_non_ascii;
        errors::ErrorDetailsWithoutCodePage details = detailsFor(
            errors::ErrorDetails::Error::invalid_digit_character_in_ordinal, type_token);
        details.type = errors::ErrorDetails::Type::err;
        CompileError err = addErrorDetails(this, details);
        if (err != CompileError::Ok) return err;
        details = detailsFor(errors::ErrorDetails::Error::win32_non_ascii_ordinal, type_token);
        details.type = errors::ErrorDetails::Type::note;
        details.print_source_line = false;
        details.extra.number = win32_rc_ordinal.ordinal;
        return addErrorDetailsAndFail(this, details);
    }
    case ResourceHeader::InitError::IdNonAsciiOrdinal: {
        res::NameOrOrdinal win32_rc_ordinal;
        bool has_non_ascii = res::NameOrOrdinal::maybeNonAsciiOrdinalFromString(
            id_bytes, win32_rc_ordinal);
        assert(has_non_ascii);
        (void)has_non_ascii;
        errors::ErrorDetailsWithoutCodePage details = detailsFor(
            errors::ErrorDetails::Error::invalid_digit_character_in_ordinal, id_token);
        details.type = errors::ErrorDetails::Type::err;
        CompileError err = addErrorDetails(this, details);
        if (err != CompileError::Ok) return err;
        details = detailsFor(errors::ErrorDetails::Error::win32_non_ascii_ordinal, id_token);
        details.type = errors::ErrorDetails::Type::note;
        details.print_source_line = false;
        details.extra.number = win32_rc_ordinal.ordinal;
        return addErrorDetailsAndFail(this, details);
    }
    }
    return CompileError::Ok;
}

res::Language Compiler::languageFromLanguageStatement(
    const ast::Node::LanguageStatement *language_statement, std::string_view source,
    const ast::CodePageLookup *code_page_lookup) {
    literals::Number primary = evaluateNumberExpression(
        language_statement->primary_language_id, source, code_page_lookup);
    literals::Number sublanguage = evaluateNumberExpression(
        language_statement->sublanguage_id, source, code_page_lookup);
    res::Language language{};
    language.primary_language_id = static_cast<uint16_t>(primary.value);
    language.sublanguage_id = static_cast<uint16_t>(sublanguage.value);
    return language;
}

std::optional<res::Language> Compiler::getLanguageFromOptionalStatements(
    const std::vector<ast::Node *> &statements, std::string_view source,
    const ast::CodePageLookup *code_page_lookup) {
    for (ast::Node *node : statements) {
        if (node->id == ast::Node::Id::language_statement) {
            ast::Node::LanguageStatement *language_statement =
                reinterpret_cast<ast::Node::LanguageStatement *>(node);
            return languageFromLanguageStatement(
                language_statement, source, code_page_lookup);
        }
    }
    return std::nullopt;
}

CompileError Compiler::writeEmptyResource(utils::Writer *writer) {
    ResourceHeader header{};
    ResourceHeaderGuard header_guard{&header};
    header.name_value = res::NameOrOrdinal(static_cast<uint16_t>(0));
    header.type_value = res::NameOrOrdinal(static_cast<uint16_t>(0));
    header.language.primary_language_id = 0;
    header.language.sublanguage_id = 0;
    header.memory_flags = res::MemoryFlags{0};
    header.data_size = 0;
    header.version = 0;
    header.characteristics = 0;
    return header.writeAssertNoOverflow(writer);
}

literals::SourceBytes Compiler::sourceBytesForToken(lex::Token token) const {
    literals::SourceBytes bytes;
    bytes.slice = token.slice(source);
    bytes.code_page = input_code_pages->getForToken(token);
    return bytes;
}

CompileError Compiler::parseQuotedStringAsWideString(
    lex::Token token, std::u16string &out) {
    literals::StringParseOptions options;
    options.start_column = token.calculateColumn(source, 8, std::nullopt);
    options.diagnostics = errContext(this, token);
    options.output_code_page = output_code_pages->getForToken(token);
    literals::AllocatorError err = literals::parseQuotedStringAsWideString(
        sourceBytesForToken(token), options, out);
    if (err != literals::AllocatorError::Ok) return CompileError::OutOfMemory;
    return CompileError::Ok;
}

} // namespace compile
} // namespace rc
