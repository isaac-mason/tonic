#pragma once

#include <string_view>

#include "rc/code_pages.h"

namespace rc {
namespace source_mapping {
struct SourceMappings;
}

namespace disjoint_code_page {

bool hasDisjointCodePage(
    std::string_view source, const source_mapping::SourceMappings *source_mappings,
    code_pages::SupportedCodePage default_code_page);

} // namespace disjoint_code_page
} // namespace rc
