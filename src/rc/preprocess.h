#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "rc/compile.h"

namespace rc {

// Aro resolves include paths before printing them, so diagnostics never carry
// a leading "./" component.
std::string normalizeDiagnosticPath(std::string_view path);

// argv[0] is the command name; the rest are resinator's preprocessor arguments exactly as `cli.zig` builds them. On success the
// preprocessed text (line directives, whitespace preserved, as Aro's `pp.preserve_whitespace` with `.line_directives`) is
// appended to `output`. On failure returns false and appends clang's diagnostics, formatted as resinator reports a
// preprocess error, to `errors`. When `dependencies` is not null every file the preprocessor opened is recorded in it in the
// order resinator records them (`Dependencies` is in `compile.h`).
bool preprocess(const std::vector<std::string> &argv, std::string &output, std::string &errors, compile::Dependencies *dependencies);

} // namespace rc
