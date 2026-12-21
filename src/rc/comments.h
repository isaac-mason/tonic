#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace rc {
namespace source_mapping {
struct SourceMappings;
}

namespace comments {

enum class RemoveCommentsError { Ok, OutOfMemory };

RemoveCommentsError removeComments(
    std::string_view source, uint8_t *buf, size_t buf_len,
    source_mapping::SourceMappings *source_mappings, std::string_view &out);

RemoveCommentsError removeCommentsAlloc(
    std::string_view source, source_mapping::SourceMappings *source_mappings, std::string &out);

} // namespace comments
} // namespace rc
