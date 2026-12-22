#!/bin/sh
set -eu
unset ASMFLAGS CFLAGS CPPFLAGS CXXFLAGS LDFLAGS

tonic=
llvm_source=
target=
out=
while [ "$#" -gt 0 ]; do
    case $1 in
    --tonic)
        [ "$#" -ge 2 ] || { echo "capture-builtins: missing value for $1" >&2; exit 2; }
        tonic=$2
        shift 2
        ;;
    --llvm-source)
        [ "$#" -ge 2 ] || { echo "capture-builtins: missing value for $1" >&2; exit 2; }
        llvm_source=$2
        shift 2
        ;;
    --target)
        [ "$#" -ge 2 ] || { echo "capture-builtins: missing value for $1" >&2; exit 2; }
        target=$2
        shift 2
        ;;
    --out)
        [ "$#" -ge 2 ] || { echo "capture-builtins: missing value for $1" >&2; exit 2; }
        out=$2
        shift 2
        ;;
    *)
        echo "capture-builtins: unknown argument $1" >&2
        exit 2
        ;;
    esac
done
if [ -z "$tonic" ] || [ -z "$llvm_source" ] || [ -z "$target" ] || [ -z "$out" ]; then
    echo "usage: $0 --tonic <tonic> --llvm-source <llvm-project> --target <target> --out <file>" >&2
    exit 2
fi

tonic=$(cd -P "$(dirname "$tonic")" && pwd)/$(basename "$tonic")
[ -x "$tonic" ] || { echo "capture-builtins: $tonic is not executable" >&2; exit 1; }
[ -d "$llvm_source/compiler-rt/lib/builtins" ] || {
    echo "capture-builtins: $llvm_source is not an LLVM source tree" >&2
    exit 1
}
llvm_source=$(cd -P "$llvm_source" && pwd)

arch=$(printf '%s\n' "$target" | cut -d- -f1)
os=$(printf '%s\n' "$target" | cut -d- -f2)
abi=$(printf '%s\n' "$target" | cut -d- -f3 -s)
case $arch in
x86_64 | aarch64 | wasm32 | wasm64) ;;
*)
    echo "capture-builtins: unknown target $target" >&2
    exit 2
    ;;
esac
case $os in
linux)
    system_name=Linux
    triple_os=linux
    ;;
windows)
    system_name=Windows
    triple_os=windows-gnu
    ;;
macos)
    system_name=Generic
    triple_os=darwin
    ;;
freestanding | none)
    system_name=Generic
    triple_os=none
    ;;
*)
    echo "capture-builtins: unknown target $target" >&2
    exit 2
    ;;
esac
case $os in
macos) compile_target=$target.11.0 ;;
*) compile_target=$target ;;
esac
if [ "$os" = linux ] && [ "$abi" = none ]; then
    compile_target=$arch-linux-musl
fi
if [ "$arch" = wasm32 ] || [ "$arch" = wasm64 ]; then
    compiler_triple=$arch-unknown-unknown
else
    compiler_triple=$arch-unknown-$triple_os
fi

work=$(mktemp -d "${TMPDIR:-/tmp}/tonic-capture-builtins.XXXXXX")
work=$(cd -P "$work" && pwd)
trap 'rm -rf "$work"' EXIT HUP INT TERM
wrappers=$work/wrappers
build=$work/build
mkdir -p "$wrappers" "$build"
cat >"$wrappers/cc.sh" <<EOF
#!/bin/sh
set -eu
arguments=""
skip=0
for argument in "\$@"; do
    if [ "\$skip" = 1 ]; then skip=0; continue; fi
    case "\$argument" in
        --target=*) ;;
        -target) skip=1 ;;
        *) arguments="\$arguments '\$argument'" ;;
    esac
done
eval exec "$tonic" cc -target $compile_target -ffile-prefix-map=$llvm_source=llvm-project \$arguments
EOF
cat >"$wrappers/ar.sh" <<EOF
#!/bin/sh
exec "$tonic" ar "\$@"
EOF
cat >"$wrappers/ranlib.sh" <<EOF
#!/bin/sh
exec "$tonic" ranlib "\$@"
EOF
chmod +x "$wrappers/cc.sh" "$wrappers/ar.sh" "$wrappers/ranlib.sh"

set -- cmake -S "$llvm_source/compiler-rt/lib/builtins" -B "$build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_SYSTEM_NAME="$system_name" \
    -DCMAKE_SYSTEM_PROCESSOR="$arch" \
    -DCMAKE_C_COMPILER="$wrappers/cc.sh" \
    -DCMAKE_ASM_COMPILER="$wrappers/cc.sh" \
    -DCMAKE_CXX_COMPILER="$wrappers/cc.sh" \
    -DCMAKE_AR="$wrappers/ar.sh" \
    -DCMAKE_RANLIB="$wrappers/ranlib.sh" \
    -DCMAKE_C_COMPILER_WORKS=ON \
    -DCMAKE_CXX_COMPILER_WORKS=ON \
    -DCMAKE_ASM_COMPILER_WORKS=ON \
    -DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON \
    -DCOMPILER_RT_EXCLUDE_ATOMIC_BUILTIN=OFF \
    -DCMAKE_C_COMPILER_TARGET="$compiler_triple" \
    -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
    -DCOMPILER_RT_OS_DIR=.
if [ "$os" = freestanding ] || [ "$abi" = none ]; then
    set -- "$@" -DCOMPILER_RT_BAREMETAL_BUILD=ON
fi
"$@" >"$work/configure.log" 2>&1 || {
    cat "$work/configure.log" >&2
    exit 1
}

mkdir -p "$(dirname "$out")"
# CMake adds LLVM's third-party siphash include to every builtins compile; only include directories inside compiler-rt/lib/builtins belong to the recipe.
awk -v llvm_source="$llvm_source" -v build_dir="$build" '
function norm(path,    n, parts, i, stack, k, out) {
    n = split(path, parts, "/")
    k = 0
    for (i = 1; i <= n; i++) {
        if (parts[i] == "" || parts[i] == ".") continue
        if (parts[i] == "..") { if (k > 0) k--; continue }
        stack[++k] = parts[i]
    }
    out = (substr(path, 1, 1) == "/" ? "/" : "")
    for (i = 1; i <= k; i++) out = out (i > 1 ? "/" : "") stack[i]
    return out
}
function strip_prefix(path, prefix) {
    return substr(path, length(prefix) + 2)
}
function emit(record,    flags, tokens, i, count, token, path, rel, line, raw, name, n, parts, rel_build, source_rel, source_path, pending_include) {
    raw = rec_source[record]
    if (substr(raw, 1, length(build_dir) + 1) == build_dir "/") {
        rel_build = substr(raw, length(build_dir) + 2)
        if (rel_build in custom) raw = custom[rel_build]
    }
    source_path = norm(raw)
    if (source_path != builtins && substr(source_path, 1, length(builtins) + 1) != builtins "/") {
        print "capture-builtins: source outside compiler-rt/lib/builtins: " raw > "/dev/stderr"
        exit 1
    }
    source_rel = strip_prefix(source_path, builtins)
    n = split(rec_output[record], parts, "/")
    name = parts[n]
    flags = ""
    count = split(rec_defines[record] " " rec_includes[record] " " rec_flags[record], tokens, /[ \t]+/)
    pending_include = 0
    for (i = 1; i <= count; i++) {
        token = tokens[i]
        if (token == "") continue
        if (token == "-I") { pending_include = 1; continue }
        if (pending_include) {
            token = "-I" token
            pending_include = 0
        }
        if (substr(token, 1, 2) == "-I") {
            path = substr(token, 3)
            if (substr(path, 1, 1) != "/") path = build_dir "/" path
            path = norm(path)
            if (path != builtins && substr(path, 1, length(builtins) + 1) != builtins "/") continue
            rel = strip_prefix(path, llvm_source)
            token = "-I@root@/llvm/" rel
        }
        flags = flags (flags == "" ? "" : " ") token
    }
    line = name " " source_rel (flags == "" ? "" : " " flags)
    print line
}
BEGIN {
    builtins = norm(llvm_source "/compiler-rt/lib/builtins")
    in_block = 0
    records = 0
}
/^build / {
    if ($3 == "|" && $5 == "CUSTOM_COMMAND") {
        custom[$2] = $6
        next
    }
    if ($3 ~ /^(C|CXX|ASM)_COMPILER__/) {
        records++
        rec_output[records] = $2
        sub(/:$/, "", rec_output[records])
        rec_source[records] = $4
        rec_defines[records] = ""
        rec_includes[records] = ""
        rec_flags[records] = ""
        in_block = 1
        next
    }
}
in_block && /^  DEFINES = / { rec_defines[records] = substr($0, 13); next }
in_block && /^  INCLUDES = / { rec_includes[records] = substr($0, 14); next }
in_block && /^  FLAGS = / { rec_flags[records] = substr($0, 11); next }
in_block && /^$/ {
    in_block = 0
    next
}
END {
    if (records == 0) {
        print "capture-builtins: the configure produced no compile commands" > "/dev/stderr"
        exit 1
    }
    for (r = 1; r <= records; r++) emit(r)
}
' "$build/build.ninja" >"$out"
