#pragma once

#include <cstdio>
#include <optional>
#include <string>

namespace rc {
namespace files {

std::FILE *open(const char *path, const char *mode);
int remove(const char *path);
int status(const char *path, bool &directory);
std::optional<std::string> variable(const char *name);

}
}
