#include "test.h"

#include <optional>
#include <string_view>

#include "rc/cvtres.h"

using rc::cvtres::fromStringIgnoreCase;
using rc::cvtres::supported_targets;

TEST("fromStringIgnoreCase") {
    EXPECT_EQ(supported_targets::Arch::x64,
              fromStringIgnoreCase("x64"));
    EXPECT_EQ(supported_targets::Arch::x64,
              fromStringIgnoreCase("X64"));
    EXPECT_EQ(supported_targets::Arch::aarch64,
              fromStringIgnoreCase("Aarch64"));
    EXPECT_EQ(std::nullopt, fromStringIgnoreCase("armzzz"));
    EXPECT_EQ(std::nullopt,
              fromStringIgnoreCase(
                  "long string that is longer than any field"));
}
