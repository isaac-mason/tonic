#include "rc/source_mapping.h"

#include <cassert>
#include <limits>
#include <utility>
#include <vector>

namespace rc {
namespace source_mapping {

namespace {

ParseAndRemoveLineCommandsError mapHandleLineEndError(HandleLineEndError err) {
    switch (err) {
    case HandleLineEndError::Ok: return ParseAndRemoveLineCommandsError::Ok;
    case HandleLineEndError::OutOfMemory: return ParseAndRemoveLineCommandsError::OutOfMemory;
    case HandleLineEndError::LineNumberOverflow: return ParseAndRemoveLineCommandsError::LineNumberOverflow;
    }
    return ParseAndRemoveLineCommandsError::Ok;
}

ParseAndRemoveLineCommandsError mapHandleLineCommandError(HandleLineCommandError err) {
    switch (err) {
    case HandleLineCommandError::Ok: return ParseAndRemoveLineCommandsError::Ok;
    case HandleLineCommandError::OutOfMemory: return ParseAndRemoveLineCommandsError::OutOfMemory;
    case HandleLineCommandError::InvalidLineCommand: return ParseAndRemoveLineCommandsError::InvalidLineCommand;
    }
    return ParseAndRemoveLineCommandsError::Ok;
}

} // namespace

void StringTable::deinit() {
    data.clear();
    map.clear();
}

PutError StringTable::put(std::string_view value, uint32_t &out) {
    std::string key(value);
    auto it = map.find(key);
    if (it != map.end()) {
        out = it->second;
        return PutError::Ok;
    }

    uint32_t offset = static_cast<uint32_t>(data.size());

    if (!value.empty()) data.append(value.data(), value.size());
    data.push_back('\0');

    map.emplace(std::move(key), offset);

    out = offset;
    return PutError::Ok;
}

std::string_view StringTable::get(uint32_t offset) const {
    assert(offset < data.size());
    return std::string_view(data.data() + offset);
}

std::optional<uint32_t> StringTable::getOffset(std::string_view value) const {
    auto it = map.find(std::string(value));
    if (it == map.end()) return std::nullopt;
    return it->second;
}

void SourceMappings::deinit() {
    files.deinit();
    sources.clear();
}

SourceMappings::Source *SourceMappings::findNode(size_t line) {
    auto it = sources.upper_bound(line);
    if (it == sources.begin()) return nullptr;
    --it;
    return &it->second;
}

const SourceMappings::Source *SourceMappings::findNode(size_t line) const {
    auto it = sources.upper_bound(line);
    if (it == sources.begin()) return nullptr;
    --it;
    return &it->second;
}

SetError SourceMappings::set(size_t line_num, size_t corresponding_line_num, uint32_t filename_offset) {
    Source *maybe_node = findNode(line_num);

    bool need_new_node;
    if (maybe_node) {
        if (maybe_node->filename_offset != filename_offset) {
            need_new_node = true;
        } else {
            __int128 exist_delta =
                static_cast<__int128>(maybe_node->corresponding_start_line) -
                static_cast<__int128>(maybe_node->start_line);
            __int128 cur_delta =
                static_cast<__int128>(corresponding_line_num) -
                static_cast<__int128>(line_num);
            need_new_node = exist_delta != cur_delta;
        }
    } else {
        need_new_node = true;
    }
    if (need_new_node) {
        // spans must not overlap
        if (maybe_node) {
            assert(maybe_node->start_line != line_num);
        }

        Source key{
            line_num,
            0,
            corresponding_line_num,
            filename_offset,
        };
        sources.emplace(line_num, key);
    }
    if (line_num > end_line) {
        end_line = line_num;
    }
    return SetError::Ok;
}

std::optional<SourceMappings::Source> SourceMappings::get(size_t line_num) const {
    const Source *node = findNode(line_num);
    if (!node) return std::nullopt;
    return *node;
}

std::optional<SourceMappings::CorrespondingSpan> SourceMappings::getCorrespondingSpan(size_t line_num) const {
    std::optional<Source> source_opt = get(line_num);
    if (!source_opt.has_value()) return std::nullopt;
    const Source &source = *source_opt;
    size_t diff = line_num - source.start_line;
    size_t start_line = source.corresponding_start_line + (line_num == source.start_line ? 0 : source.span + diff);
    size_t end_line = start_line + (line_num == source.start_line ? source.span : 0);
    return CorrespondingSpan{
        start_line,
        end_line,
        source.filename_offset,
    };
}

CollapseError SourceMappings::collapse(size_t line_num, size_t num_following_lines_to_collapse) {
    assert(num_following_lines_to_collapse > 0);
    Source *node = findNode(line_num);
    assert(node != nullptr);
    const size_t span_diff = num_following_lines_to_collapse;
    if (node->start_line != line_num) {
        size_t offset = line_num - node->start_line;
        Source key{
            line_num,
            num_following_lines_to_collapse,
            node->corresponding_start_line + node->span + offset,
            node->filename_offset,
        };
        auto inserted = sources.emplace(line_num, key);
        node = &inserted.first->second;
    } else {
        node->span += span_diff;
    }

    size_t current_start = node->start_line;
    size_t prev_start = current_start;
    auto it = sources.upper_bound(current_start);
    while (it != sources.end()) {
        auto next = it;
        ++next;
        auto handle = sources.extract(it);
        handle.key() -= span_diff;
        handle.mapped().start_line -= span_diff;

        // This can only really happen if there are #line commands within
        // a multiline comment, which should be skipped over.
        assert(prev_start <= handle.mapped().start_line);
        prev_start = handle.mapped().start_line;
        sources.insert(std::move(handle));
        it = next;
    }
    end_line -= span_diff;
    return CollapseError::Ok;
}

bool SourceMappings::isRootFile(size_t line_num) const {
    std::optional<Source> source = get(line_num);
    if (!source.has_value()) return false;
    return source->filename_offset == root_filename_offset;
}

ParseAndRemoveLineCommandsError parseAndRemoveLineCommands(
    std::string_view source, uint8_t *buf, size_t buf_len,
    ParseAndRemoveLineCommandsOptions options, ParseLineCommandsResult &out) {
    ParseLineCommandsResult parse_result;
    CurrentMapping current_mapping;

    if (options.initial_filename.has_value()) {
        std::string_view initial_filename = *options.initial_filename;
        if (!initial_filename.empty()) current_mapping.filename.append(initial_filename.data(), initial_filename.size());
        uint32_t offset = 0;
        PutError put_err = parse_result.mappings.files.put(initial_filename, offset);
        if (put_err != PutError::Ok) return ParseAndRemoveLineCommandsError::OutOfMemory;
        parse_result.mappings.root_filename_offset = offset;
    }

    // This implementation attempts to be comment and string aware in order
    // to avoid errant #line <num> "<filename>" within multiline comments
    // leading to problems in the source mapping after comments are removed,
    // but it is not a perfect implementation (intentionally).
    //
    // The current implementation does not handle cases like
    //  /* foo */ #line ...
    //  #line ... // foo
    //  #line ... /* foo ...
    //  etc
    //
    // (the first example will not be recognized as a #line command, the second
    // and third will error with InvalidLineCommand)
    //
    // This is fine, though, since #line commands are generated by the
    // preprocessor so in normal circumstances they will be well-formed and
    // consistent. The only realistic way the imperfect implementation could
    // affect a 'real' use-case would be someone taking the output of a
    // preprocessor, editing it manually to add comments before/after #line
    // commands, and then running it through resinator with /:no-preprocess.

    assert(buf_len >= source.size());
    utils::UncheckedSliceWriter result{0, buf, buf_len};
    enum class State {
        line_start,
        preprocessor,
        non_preprocessor,
        forward_slash,
        line_comment,
        multiline_comment,
        multiline_comment_end,
        single_quoted,
        single_quoted_escape,
        double_quoted,
        double_quoted_escape,
    };
    State state = State::line_start;
    size_t index = 0;
    std::optional<size_t> pending_start = std::nullopt;
    size_t preprocessor_start = 0;
    size_t line_number = 1;
    while (index < source.size()) {
        uint8_t c = static_cast<uint8_t>(source[index]);
        bool restart_switch = false;
        do {
            restart_switch = false;
            switch (state) {
            case State::line_start:
                switch (c) {
                case '#': {
                    preprocessor_start = index;
                    state = State::preprocessor;
                    if (!pending_start.has_value()) {
                        pending_start = index;
                    }
                    break;
                }
                case '\r': case '\n': {
                    bool is_crlf = formsLineEndingPair(source, c, index + 1);
                    if (!current_mapping.ignore_contents) {
                        HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
                        if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);

                        result.write(c);
                        if (is_crlf) result.write(static_cast<uint8_t>(source[index + 1]));
                        line_number += 1;
                    }
                    if (is_crlf) index += 1;
                    pending_start = std::nullopt;
                    break;
                }
                case ' ': case '\t': case '\x0b': case '\x0c': {
                    if (!pending_start.has_value()) {
                        pending_start = index;
                    }
                    break;
                }
                case '/': {
                    if (!current_mapping.ignore_contents) {
                        size_t start = pending_start.has_value() ? *pending_start : index;
                        result.writeSlice(source.substr(start, index + 1 - start));
                        pending_start = std::nullopt;
                    }
                    state = State::forward_slash;
                    break;
                }
                case '\'': {
                    if (!current_mapping.ignore_contents) {
                        size_t start = pending_start.has_value() ? *pending_start : index;
                        result.writeSlice(source.substr(start, index + 1 - start));
                        pending_start = std::nullopt;
                    }
                    state = State::single_quoted;
                    break;
                }
                case '"': {
                    if (!current_mapping.ignore_contents) {
                        size_t start = pending_start.has_value() ? *pending_start : index;
                        result.writeSlice(source.substr(start, index + 1 - start));
                        pending_start = std::nullopt;
                    }
                    state = State::double_quoted;
                    break;
                }
                default: {
                    state = State::non_preprocessor;
                    if (pending_start.has_value()) {
                        if (!current_mapping.ignore_contents) {
                            result.writeSlice(source.substr(*pending_start, index + 1 - *pending_start));
                        }
                        pending_start = std::nullopt;
                        continue;
                    }
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    break;
                }
                }
                break;
            case State::forward_slash:
                switch (c) {
                case '\r': case '\n': {
                    bool is_crlf = formsLineEndingPair(source, c, index + 1);
                    if (!current_mapping.ignore_contents) {
                        HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
                        if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);

                        result.write(c);
                        if (is_crlf) result.write(static_cast<uint8_t>(source[index + 1]));
                        line_number += 1;
                    }
                    if (is_crlf) index += 1;
                    state = State::line_start;
                    pending_start = std::nullopt;
                    break;
                }
                case '/': {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::line_comment;
                    break;
                }
                case '*': {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::multiline_comment;
                    break;
                }
                default: {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::non_preprocessor;
                    break;
                }
                }
                break;
            case State::line_comment:
                switch (c) {
                case '\r': case '\n': {
                    bool is_crlf = formsLineEndingPair(source, c, index + 1);
                    if (!current_mapping.ignore_contents) {
                        HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
                        if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);

                        result.write(c);
                        if (is_crlf) result.write(static_cast<uint8_t>(source[index + 1]));
                        line_number += 1;
                    }
                    if (is_crlf) index += 1;
                    state = State::line_start;
                    pending_start = std::nullopt;
                    break;
                }
                default: {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    break;
                }
                }
                break;
            case State::multiline_comment:
                switch (c) {
                case '\r': case '\n': {
                    bool is_crlf = formsLineEndingPair(source, c, index + 1);
                    if (!current_mapping.ignore_contents) {
                        HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
                        if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);

                        result.write(c);
                        if (is_crlf) result.write(static_cast<uint8_t>(source[index + 1]));
                        line_number += 1;
                    }
                    if (is_crlf) index += 1;
                    pending_start = std::nullopt;
                    break;
                }
                case '*': {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::multiline_comment_end;
                    break;
                }
                default: {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    break;
                }
                }
                break;
            case State::multiline_comment_end:
                switch (c) {
                case '\r': case '\n': {
                    bool is_crlf = formsLineEndingPair(source, c, index + 1);
                    if (!current_mapping.ignore_contents) {
                        HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
                        if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);

                        result.write(c);
                        if (is_crlf) result.write(static_cast<uint8_t>(source[index + 1]));
                        line_number += 1;
                    }
                    if (is_crlf) index += 1;
                    state = State::multiline_comment;
                    pending_start = std::nullopt;
                    break;
                }
                case '/': {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::non_preprocessor;
                    break;
                }
                case '*': {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    // stay in multiline_comment_end state
                    break;
                }
                default: {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::multiline_comment;
                    break;
                }
                }
                break;
            case State::single_quoted:
                switch (c) {
                case '\r': case '\n': {
                    bool is_crlf = formsLineEndingPair(source, c, index + 1);
                    if (!current_mapping.ignore_contents) {
                        HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
                        if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);

                        result.write(c);
                        if (is_crlf) result.write(static_cast<uint8_t>(source[index + 1]));
                        line_number += 1;
                    }
                    if (is_crlf) index += 1;
                    state = State::line_start;
                    pending_start = std::nullopt;
                    break;
                }
                case '\\': {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::single_quoted_escape;
                    break;
                }
                case '\'': {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::non_preprocessor;
                    break;
                }
                default: {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    break;
                }
                }
                break;
            case State::single_quoted_escape:
                switch (c) {
                case '\r': case '\n': {
                    bool is_crlf = formsLineEndingPair(source, c, index + 1);
                    if (!current_mapping.ignore_contents) {
                        HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
                        if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);

                        result.write(c);
                        if (is_crlf) result.write(static_cast<uint8_t>(source[index + 1]));
                        line_number += 1;
                    }
                    if (is_crlf) index += 1;
                    state = State::line_start;
                    pending_start = std::nullopt;
                    break;
                }
                default: {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::single_quoted;
                    break;
                }
                }
                break;
            case State::double_quoted:
                switch (c) {
                case '\r': case '\n': {
                    bool is_crlf = formsLineEndingPair(source, c, index + 1);
                    if (!current_mapping.ignore_contents) {
                        HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
                        if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);

                        result.write(c);
                        if (is_crlf) result.write(static_cast<uint8_t>(source[index + 1]));
                        line_number += 1;
                    }
                    if (is_crlf) index += 1;
                    state = State::line_start;
                    pending_start = std::nullopt;
                    break;
                }
                case '\\': {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::double_quoted_escape;
                    break;
                }
                case '"': {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::non_preprocessor;
                    break;
                }
                default: {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    break;
                }
                }
                break;
            case State::double_quoted_escape:
                switch (c) {
                case '\r': case '\n': {
                    bool is_crlf = formsLineEndingPair(source, c, index + 1);
                    if (!current_mapping.ignore_contents) {
                        HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
                        if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);

                        result.write(c);
                        if (is_crlf) result.write(static_cast<uint8_t>(source[index + 1]));
                        line_number += 1;
                    }
                    if (is_crlf) index += 1;
                    state = State::line_start;
                    pending_start = std::nullopt;
                    break;
                }
                default: {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::double_quoted;
                    break;
                }
                }
                break;
            case State::preprocessor:
                switch (c) {
                case '\r': case '\n': {
                    // Now that we have the full line we can decide what to do with it
                    std::string_view preprocessor_str = source.substr(preprocessor_start, index - preprocessor_start);
                    if (preprocessor_str.substr(0, 5) == "#line") {
                        HandleLineCommandError err = handleLineCommand(preprocessor_str, &current_mapping);
                        if (err != HandleLineCommandError::Ok) return mapHandleLineCommandError(err);
                        bool is_crlf = formsLineEndingPair(source, c, index + 1);
                        if (is_crlf) index += 1;
                        state = State::line_start;
                        pending_start = std::nullopt;
                    } else {
                        // Backtrack and reparse the line in the non_preprocessor state,
                        // since it's possible that this line contains a multiline comment
                        // start, etc.
                        state = State::non_preprocessor;
                        index = *pending_start;
                        pending_start = std::nullopt;
                        // TODO: This is a hacky way to implement this, c needs to be
                        //       updated since we're using continue :state here
                        c = static_cast<uint8_t>(source[index]);
                        // continue to avoid the index += 1 of the while loop
                        restart_switch = true;
                        break;
                    }
                    break;
                }
                default:
                    break;
                }
                break;
            case State::non_preprocessor:
                switch (c) {
                case '\r': case '\n': {
                    bool is_crlf = formsLineEndingPair(source, c, index + 1);
                    if (!current_mapping.ignore_contents) {
                        HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
                        if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);

                        result.write(c);
                        if (is_crlf) result.write(static_cast<uint8_t>(source[index + 1]));
                        line_number += 1;
                    }
                    if (is_crlf) index += 1;
                    state = State::line_start;
                    pending_start = std::nullopt;
                    break;
                }
                case '/': {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::forward_slash;
                    break;
                }
                case '\'': {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::single_quoted;
                    break;
                }
                case '"': {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    state = State::double_quoted;
                    break;
                }
                default: {
                    if (!current_mapping.ignore_contents) {
                        result.write(c);
                    }
                    break;
                }
                }
                break;
            }
        } while (restart_switch);
        index += 1;
    }

    switch (state) {
    case State::line_start:
        break;
    case State::forward_slash:
    case State::line_comment:
    case State::multiline_comment:
    case State::multiline_comment_end:
    case State::single_quoted:
    case State::single_quoted_escape:
    case State::double_quoted:
    case State::double_quoted_escape:
    case State::non_preprocessor: {
        HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
        if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);
        break;
    }
    case State::preprocessor: {
        // Now that we have the full line we can decide what to do with it
        std::string_view preprocessor_str = source.substr(preprocessor_start, index - preprocessor_start);
        if (preprocessor_str.substr(0, 5) == "#line") {
            HandleLineCommandError err = handleLineCommand(preprocessor_str, &current_mapping);
            if (err != HandleLineCommandError::Ok) return mapHandleLineCommandError(err);
        } else {
            HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
            if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);
            if (!current_mapping.ignore_contents) {
                result.writeSlice(source.substr(*pending_start, index - *pending_start));
            }
        }
        break;
    }
    }

    // Remove whitespace from the end of the result. This avoids issues when the
    // preprocessor adds a newline to the end of the file, since then the
    // post-preprocessed source could have more lines than the corresponding input source and
    // the inserted line can't be mapped to any lines in the original file.
    // There's no way that whitespace at the end of a file can affect the parsing
    // of the RC script so this is okay to do unconditionally.
    // TODO: There might be a better way around this
    std::string_view written = result.getWritten();
    while (!written.empty() && utils::asciiIsWhitespace(static_cast<uint8_t>(written.back()))) {
        written.remove_suffix(1);
    }
    if (!written.empty()) {
        parse_result.result.assign(written.data(), written.size());
    } else {
        parse_result.result.clear();
    }

    // If there have been no line mappings at all, then we're dealing with an empty file.
    // In this case, we want to fake a line mapping just so that we return something
    // that is useable in the same way that a non-empty mapping would be.
    if (parse_result.mappings.sources.empty()) {
        HandleLineEndError err = handleLineEnd(line_number, &parse_result.mappings, &current_mapping);
        if (err != HandleLineEndError::Ok) return mapHandleLineEndError(err);
    }

    out = std::move(parse_result);
    return ParseAndRemoveLineCommandsError::Ok;
}

/// Note: This should function the same as lex.LineHandler.currentIndexFormsLineEndingPair
bool formsLineEndingPair(std::string_view source, uint8_t line_ending, size_t next_index) {
    if (next_index >= source.size()) return false;

    uint8_t next_ending = static_cast<uint8_t>(source[next_index]);
    return utils::isLineEndingPair(line_ending, next_ending);
}

HandleLineEndError handleLineEnd(
    size_t post_processed_line_number, SourceMappings *mapping, CurrentMapping *current_mapping) {
    uint32_t filename_offset = 0;
    PutError put_err = mapping->files.put(current_mapping->filename, filename_offset);
    if (put_err != PutError::Ok) return HandleLineEndError::OutOfMemory;

    SetError set_err = mapping->set(post_processed_line_number, current_mapping->line_num, filename_offset);
    if (set_err != SetError::Ok) return HandleLineEndError::OutOfMemory;

    if (current_mapping->line_num == std::numeric_limits<size_t>::max()) return HandleLineEndError::LineNumberOverflow;
    current_mapping->line_num += 1;
    current_mapping->pending = false;
    return HandleLineEndError::Ok;
}

// TODO: Might want to provide diagnostics on invalid line commands instead of just returning
HandleLineCommandError handleLineCommand(std::string_view line_command, CurrentMapping *current_mapping) {
    // TODO: Are there other whitespace characters that should be included?
    utils::TokenizeAny tokenizer = utils::tokenizeAny(line_command, " \t");
    std::optional<std::string_view> line_directive_opt = tokenizer.next();
    if (!line_directive_opt.has_value()) return HandleLineCommandError::InvalidLineCommand; // #line
    std::string_view line_directive = *line_directive_opt;
    if (line_directive != "#line") return HandleLineCommandError::InvalidLineCommand;
    std::optional<std::string_view> linenum_str_opt = tokenizer.next();
    if (!linenum_str_opt.has_value()) return HandleLineCommandError::InvalidLineCommand;
    size_t linenum = 0;
    if (!utils::parseUnsigned(*linenum_str_opt, 10, linenum)) return HandleLineCommandError::InvalidLineCommand;
    if (linenum == 0) return HandleLineCommandError::InvalidLineCommand;

    std::string_view filename_literal = tokenizer.rest();
    while (!filename_literal.empty() && utils::asciiIsWhitespace(static_cast<uint8_t>(filename_literal.back()))) {
        filename_literal.remove_suffix(1);
    }
    if (filename_literal.size() < 2) return HandleLineCommandError::InvalidLineCommand;
    bool is_quoted = filename_literal[0] == '"' && filename_literal[filename_literal.size() - 1] == '"';
    if (!is_quoted) return HandleLineCommandError::InvalidLineCommand;
    std::string_view unquoted_filename = filename_literal.substr(1, filename_literal.size() - 2);

    // Ignore <builtin> and <command line>
    if (unquoted_filename == "<builtin>" || unquoted_filename == "<command line>") {
        return HandleLineCommandError::Ok;
    }

    std::string filename;
    ParseFilenameError parse_err = parseFilename(unquoted_filename, filename);
    if (parse_err == ParseFilenameError::OutOfMemory) return HandleLineCommandError::OutOfMemory;
    if (parse_err != ParseFilenameError::Ok) return HandleLineCommandError::InvalidLineCommand;

    // \x00 bytes in the filename is incompatible with how StringTable works
    if (filename.find('\0') != std::string::npos) return HandleLineCommandError::InvalidLineCommand;

    current_mapping->line_num = linenum;
    current_mapping->filename.assign(filename);
    current_mapping->pending = true;
    current_mapping->ignore_contents =
        utils::asciiEndsWithIgnoreCase(filename, ".c") || utils::asciiEndsWithIgnoreCase(filename, ".h");
    return HandleLineCommandError::Ok;
}

ParseAndRemoveLineCommandsError parseAndRemoveLineCommandsAlloc(
    std::string_view source, ParseAndRemoveLineCommandsOptions options, ParseLineCommandsResult &out) {
    std::vector<uint8_t> buf(source.size() + 1);
    ParseLineCommandsResult result;
    ParseAndRemoveLineCommandsError err =
        parseAndRemoveLineCommands(source, buf.data(), buf.size(), options, result);
    if (err != ParseAndRemoveLineCommandsError::Ok) return err;
    out = std::move(result);
    return ParseAndRemoveLineCommandsError::Ok;
}

ParseFilenameError parseFilename(std::string_view str, std::string &out) {
    enum class State {
        string,
        escape,
        escape_hex,
        escape_octal,
        escape_u,
    };

    std::string filename;
    filename.reserve(str.size());
    State state = State::string;
    size_t index = 0;
    size_t escape_len = 0;
    uint64_t escape_val = 0;
    uint8_t escape_expected_len = 0;
    while (index < str.size()) {
        uint8_t c = static_cast<uint8_t>(str[index]);
        switch (state) {
        case State::string:
            switch (c) {
            case '\\': state = State::escape; break;
            case '"': return ParseFilenameError::InvalidString;
            default: filename.push_back(static_cast<char>(c));
            }
            break;
        case State::escape:
            switch (c) {
            case '\'': case '"': case '\\': case '?':
            case 'n': case 'r': case 't': case 'a': case 'b': case 'e': case 'f': case 'v': {
                char escaped_c = 0;
                switch (c) {
                case '\'': escaped_c = '\''; break;
                case '"': escaped_c = '"'; break;
                case '\\': escaped_c = '\\'; break;
                case '?': escaped_c = '?'; break;
                case 'n': escaped_c = '\n'; break;
                case 'r': escaped_c = '\r'; break;
                case 't': escaped_c = '\t'; break;
                case 'a': escaped_c = '\x07'; break;
                case 'b': escaped_c = '\x08'; break;
                case 'e': escaped_c = '\x1b'; break; // non-standard
                case 'f': escaped_c = '\x0c'; break;
                case 'v': escaped_c = '\x0b'; break;
                default: break;
                }
                filename.push_back(escaped_c);
                state = State::string;
                break;
            }
            case 'x': {
                escape_val = 0;
                escape_len = 0;
                state = State::escape_hex;
                break;
            }
            case '0': case '1': case '2': case '3':
            case '4': case '5': case '6': case '7': {
                escape_val = *utils::charToDigit(static_cast<char>(c), 8);
                escape_len = 1;
                state = State::escape_octal;
                break;
            }
            case 'u': {
                escape_val = 0;
                escape_len = 0;
                state = State::escape_u;
                escape_expected_len = 4;
                break;
            }
            case 'U': {
                escape_val = 0;
                escape_len = 0;
                state = State::escape_u;
                escape_expected_len = 8;
                break;
            }
            default: return ParseFilenameError::InvalidString;
            }
            break;
        case State::escape_hex:
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
                uint8_t digit = *utils::charToDigit(static_cast<char>(c), 16);
                if (escape_val != 0) {
                    uint8_t v = static_cast<uint8_t>(escape_val);
                    if (v > 255 / 16) return ParseFilenameError::InvalidString;
                    escape_val = static_cast<uint64_t>(v * 16);
                }
                uint8_t v = static_cast<uint8_t>(escape_val);
                if (v > 255 - digit) return ParseFilenameError::InvalidString;
                escape_val = static_cast<uint64_t>(v + digit);
                escape_len += 1;
                if (escape_len == 2) {
                    filename.push_back(static_cast<char>(static_cast<uint8_t>(escape_val)));
                    state = State::string;
                }
            } else {
                if (escape_len == 0) return ParseFilenameError::InvalidString;
                filename.push_back(static_cast<char>(static_cast<uint8_t>(escape_val)));
                state = State::string;
                index -= 1; // reconsume
            }
            break;
        case State::escape_octal:
            if (c >= '0' && c <= '7') {
                uint8_t digit = *utils::charToDigit(static_cast<char>(c), 8);
                if (escape_val != 0) {
                    uint8_t v = static_cast<uint8_t>(escape_val);
                    if (v > 255 / 8) return ParseFilenameError::InvalidString;
                    escape_val = static_cast<uint64_t>(v * 8);
                }
                uint8_t v = static_cast<uint8_t>(escape_val);
                if (v > 255 - digit) return ParseFilenameError::InvalidString;
                escape_val = static_cast<uint64_t>(v + digit);
                escape_len += 1;
                if (escape_len == 3) {
                    filename.push_back(static_cast<char>(static_cast<uint8_t>(escape_val)));
                    state = State::string;
                }
            } else {
                if (escape_len == 0) return ParseFilenameError::InvalidString;
                filename.push_back(static_cast<char>(static_cast<uint8_t>(escape_val)));
                state = State::string;
                index -= 1; // reconsume
            }
            break;
        case State::escape_u:
            if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
                uint8_t digit = *utils::charToDigit(static_cast<char>(c), 16);
                if (escape_val != 0) {
                    if (escape_val > 0x1fffff / 16) return ParseFilenameError::InvalidString;
                    escape_val *= 16;
                }
                if (escape_val > 0x1fffff - digit) return ParseFilenameError::InvalidString;
                escape_val += digit;
                escape_len += 1;
                if (escape_len == escape_expected_len) {
                    uint8_t buf[4];
                    std::optional<uint8_t> utf8_len = utils::utf8Encode(static_cast<uint32_t>(escape_val), buf);
                    if (!utf8_len.has_value()) return ParseFilenameError::InvalidString;
                    filename.append(reinterpret_cast<const char *>(buf), *utf8_len);
                    state = State::string;
                }
            } else {
                // Requires escape_expected_len valid hex digits
                return ParseFilenameError::InvalidString;
            }
            break;
        }
        index += 1;
    }
    switch (state) {
    case State::string: break;
    case State::escape:
    case State::escape_u: return ParseFilenameError::InvalidString;
    case State::escape_hex:
        if (escape_len == 0) return ParseFilenameError::InvalidString;
        filename.push_back(static_cast<char>(static_cast<uint8_t>(escape_val)));
        break;
    case State::escape_octal:
        filename.push_back(static_cast<char>(static_cast<uint8_t>(escape_val)));
        break;
    }

    out = std::move(filename);
    return ParseFilenameError::Ok;
}

} // namespace source_mapping
} // namespace rc
