#include "rc/disjoint_code_page.h"

#include <cstdint>
#include <optional>
#include <string_view>

#include "rc/lex.h"
#include "rc/source_mapping.h"

namespace rc {
namespace disjoint_code_page {

bool hasDisjointCodePage(
    std::string_view source, const source_mapping::SourceMappings *source_mappings,
    code_pages::SupportedCodePage default_code_page) {
    lex::LineHandler line_handler;
    line_handler.line_number = 1;
    line_handler.buffer = source;
    line_handler.last_line_ending_index = std::nullopt;
    size_t i = 0;
    while (i < source.size()) {
        std::optional<code_pages::Codepoint> codepoint_opt =
            code_pages::codepointAt(default_code_page, i, source);
        if (!codepoint_opt.has_value()) break;
        const code_pages::Codepoint codepoint = *codepoint_opt;
        const uint32_t c = codepoint.value;
        switch (c) {
        case '\r':
        case '\n':
            (void)line_handler.incrementLineNumber(i);
            if (source_mappings != nullptr && !source_mappings->isRootFile(line_handler.line_number)) {
                return false;
            }
            break;
        case ' ':
        case '\t':
        case 0xA0:
            break;
        case '#': {
            if (source_mappings != nullptr && !source_mappings->isRootFile(line_handler.line_number)) {
                return false;
            }
            const size_t start_i = i;
            while (i < source.size() && source[i] != '\r' && source[i] != '\n') {
                i += 1;
            }
            const std::string_view line = source.substr(start_i, i - start_i);
            std::optional<code_pages::SupportedCodePage> parsed = std::nullopt;
            lex::ParsePragmaCodePageError err = lex::parsePragmaCodePage(line, parsed);
            if (err == lex::ParsePragmaCodePageError::NotPragma) return false;
            if (err == lex::ParsePragmaCodePageError::Ok) {
                if (!parsed.has_value()) return false;
                return true;
            }
            // NotCodePagePragma, CodePagePragmaUnsupportedCodePage and all other errors continue.
            i += codepoint.byte_len;
            continue;
        }
        default:
            return false;
        }
        i += codepoint.byte_len;
    }
    return false;
}

} // namespace disjoint_code_page
} // namespace rc
