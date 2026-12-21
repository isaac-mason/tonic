#pragma once

#include <cstdint>
#include <optional>

namespace rc {
namespace windows1252 {

uint16_t toCodepoint(uint8_t c);
std::optional<uint8_t> bestFitFromCodepoint(uint32_t codepoint);

} // namespace windows1252
} // namespace rc
