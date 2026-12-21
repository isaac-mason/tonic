#include "rc/comments.h"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "rc/lex.h"
#include "rc/source_mapping.h"
#include "rc/utils.h"

namespace rc {
namespace comments {

namespace {

using source_mapping::SourceMappings;
using source_mapping::formsLineEndingPair;

/// Reproduces comments.handleMultilineCarriageReturn.
RemoveCommentsError handleMultilineCarriageReturn(
    std::string_view source,
    lex::LineHandler *line_handler,
    size_t index,
    utils::UncheckedSliceWriter *result,
    SourceMappings *source_mappings) {
    const bool is_lfcr_pair = line_handler->currentIndexFormsLineEndingPair(index);
    const bool is_crlf_pair = !is_lfcr_pair && formsLineEndingPair(source, '\r', index + 1);
    (void)line_handler->incrementLineNumber(index);
    if (is_lfcr_pair || is_crlf_pair) {
        result->write('\r');
    } else {
        line_handler->line_number -= 1;
        if (source_mappings != nullptr) {
            source_mapping::CollapseError err = source_mappings->collapse(line_handler->line_number, 1);
            if (err != source_mapping::CollapseError::Ok) return RemoveCommentsError::OutOfMemory;
        }
    }
    return RemoveCommentsError::Ok;
}

} // namespace

RemoveCommentsError removeComments(
    std::string_view source, uint8_t *buf, size_t buf_len,
    SourceMappings *source_mappings, std::string_view &out) {
    assert(buf_len >= source.size());
    utils::UncheckedSliceWriter result;
    result.slice = buf;
    result.len = buf_len;
    result.pos = 0;

    enum class State {
        start,
        forward_slash,
        line_comment,
        multiline_comment,
        multiline_comment_end,
        single_quoted,
        single_quoted_escape,
        double_quoted,
        double_quoted_escape,
    };
    State state = State::start;
    size_t index = 0;
    std::optional<size_t> pending_start = std::nullopt;
    lex::LineHandler line_handler;
    line_handler.line_number = 1;
    line_handler.buffer = source;
    line_handler.last_line_ending_index = std::nullopt;

    while (index < source.size()) {
        const uint8_t c = static_cast<uint8_t>(source[index]);
        switch (state) {
        case State::start:
            switch (c) {
            case '/':
                state = State::forward_slash;
                pending_start = index;
                break;
            case '\r':
            case '\n':
                (void)line_handler.incrementLineNumber(index);
                result.write(c);
                break;
            default:
                switch (c) {
                case '"':
                    state = State::double_quoted;
                    break;
                case '\'':
                    state = State::single_quoted;
                    break;
                default:
                    break;
                }
                result.write(c);
                break;
            }
            break;
        case State::forward_slash:
            switch (c) {
            case '/':
                state = State::line_comment;
                break;
            case '*':
                state = State::multiline_comment;
                break;
            default:
                (void)line_handler.maybeIncrementLineNumber(index);
                result.writeSlice(source.substr(*pending_start, index + 1 - *pending_start));
                pending_start = std::nullopt;
                state = State::start;
                break;
            }
            break;
        case State::line_comment:
            switch (c) {
            case '\r':
            case '\n':
                (void)line_handler.incrementLineNumber(index);
                result.write(c);
                state = State::start;
                break;
            default:
                break;
            }
            break;
        case State::multiline_comment:
            switch (c) {
            case '\r': {
                RemoveCommentsError err = handleMultilineCarriageReturn(
                    source, &line_handler, index, &result, source_mappings);
                if (err != RemoveCommentsError::Ok) return err;
                break;
            }
            case '\n':
                (void)line_handler.incrementLineNumber(index);
                result.write(c);
                break;
            case '*':
                state = State::multiline_comment_end;
                break;
            default:
                break;
            }
            break;
        case State::multiline_comment_end:
            switch (c) {
            case '\r': {
                RemoveCommentsError err = handleMultilineCarriageReturn(
                    source, &line_handler, index, &result, source_mappings);
                if (err != RemoveCommentsError::Ok) return err;
                if (formsLineEndingPair(source, '\r', index + 1)) {
                    state = State::multiline_comment;
                }
                break;
            }
            case '\n':
                (void)line_handler.incrementLineNumber(index);
                result.write(c);
                state = State::multiline_comment;
                break;
            case '/':
                state = State::start;
                break;
            default:
                state = State::multiline_comment;
                break;
            }
            break;
        case State::single_quoted:
            switch (c) {
            case '\r':
            case '\n':
                (void)line_handler.incrementLineNumber(index);
                state = State::start;
                result.write(c);
                break;
            case '\\':
                state = State::single_quoted_escape;
                result.write(c);
                break;
            case '\'':
                state = State::start;
                result.write(c);
                break;
            default:
                result.write(c);
                break;
            }
            break;
        case State::single_quoted_escape:
            switch (c) {
            case '\r':
            case '\n':
                (void)line_handler.incrementLineNumber(index);
                state = State::start;
                result.write(c);
                break;
            default:
                state = State::single_quoted;
                result.write(c);
                break;
            }
            break;
        case State::double_quoted:
            switch (c) {
            case '\r':
            case '\n':
                (void)line_handler.incrementLineNumber(index);
                state = State::start;
                result.write(c);
                break;
            case '\\':
                state = State::double_quoted_escape;
                result.write(c);
                break;
            case '"':
                state = State::start;
                result.write(c);
                break;
            default:
                result.write(c);
                break;
            }
            break;
        case State::double_quoted_escape:
            switch (c) {
            case '\r':
            case '\n':
                (void)line_handler.incrementLineNumber(index);
                state = State::start;
                result.write(c);
                break;
            default:
                state = State::double_quoted;
                result.write(c);
                break;
            }
            break;
        }
        index += 1;
    }

    switch (state) {
    case State::start:
    case State::line_comment:
    case State::multiline_comment:
    case State::multiline_comment_end:
    case State::single_quoted:
    case State::single_quoted_escape:
    case State::double_quoted:
    case State::double_quoted_escape:
        break;
    case State::forward_slash:
        result.writeSlice(source.substr(*pending_start, index - *pending_start));
        break;
    }

    out = result.getWritten();
    return RemoveCommentsError::Ok;
}

RemoveCommentsError removeCommentsAlloc(
    std::string_view source, SourceMappings *source_mappings, std::string &out) {
    std::vector<uint8_t> buf(source.size());
    std::string_view result;
    RemoveCommentsError err =
        removeComments(source, buf.data(), buf.size(), source_mappings, result);
    if (err != RemoveCommentsError::Ok) return err;
    if (result.size() > 0) {
        out.assign(result.data(), result.size());
    } else {
        out.clear();
    }
    return RemoveCommentsError::Ok;
}

} // namespace comments
} // namespace rc
