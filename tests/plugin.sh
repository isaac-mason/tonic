#!/bin/sh
# Check the native macOS driver with a plugin built against its Clang headers.
set -eu
tonic=$1
include=$2
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cat > "$work/plugin.cpp" <<'EOF'
#include "clang/AST/ASTConsumer.h"
#include "clang/Frontend/FrontendPluginRegistry.h"
#include <cstdio>

class Probe : public clang::PluginASTAction {
  std::unique_ptr<clang::ASTConsumer>
  CreateASTConsumer(clang::CompilerInstance &, llvm::StringRef) override {
    std::fputs("tonic-plugin-ran\n", stderr);
    return std::make_unique<clang::ASTConsumer>();
  }

  bool ParseArgs(const clang::CompilerInstance &,
                 const std::vector<std::string> &) override {
    return true;
  }

  ActionType getActionType() override { return AddAfterMainAction; }
};

static clang::FrontendPluginRegistry::Add<Probe> Registration("probe", "probe");
EOF

echo 'int value;' > "$work/value.c"
# Exercise PluginASTAction independently of the LLVM ABI guard, which
# otherwise fails first when the linker removes both sets of symbols.
for guard in 0 1; do
    c++ -std=c++17 -fno-rtti -fno-exceptions -DNDEBUG -I"$include" \
        -DLLVM_DISABLE_ABI_BREAKING_CHECKS_ENFORCING=$guard \
        -dynamiclib -undefined dynamic_lookup "$work/plugin.cpp" -o "$work/plugin-$guard.dylib"
    "$tonic" cc -target "$(uname -m | sed s/arm64/aarch64/)-macos" \
        -fplugin="$work/plugin-$guard.dylib" -c "$work/value.c" -o "$work/value-$guard.o" \
        2> "$work/log" || { cat "$work/log" >&2; exit 1; }
    grep -Fx tonic-plugin-ran "$work/log"
    test -s "$work/value-$guard.o"
done
