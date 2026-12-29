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
x86_64 | aarch64 | wasm32 | wasm64 | hexagon | powerpc | powerpc64 | powerpc64le | riscv32 | riscv64 | s390x | sparc) compiler_arch=$arch ;;
x86) compiler_arch=i386 ;;
aarch64be) compiler_arch=aarch64 ;;
arm | armeb | thumb | thumbeb) compiler_arch=arm ;;
loongarch32 | loongarch64) compiler_arch=loongarch64 ;;
mips | mipsf32 | mipsf64 | mipsf64n8 | mipsn8 | mipsr6) compiler_arch=mips ;;
mipsel | mipsf32el | mipsf64el | mipsf64n8el | mipsn8el | mipsr6el) compiler_arch=mipsel ;;
mips64 | mips64n8 | mips64r6) compiler_arch=mips64 ;;
mips64el | mips64n8el | mips64r6el) compiler_arch=mips64el ;;
sparc64) compiler_arch=sparcv9 ;;
*)
    echo "capture-builtins: unknown target $target" >&2
    exit 2
    ;;
esac
case $os in
linux)
    system_name=Linux
    triple_os=linux
    if [ "$abi" = android ]; then triple_os=linux-android29; fi
    ;;
windows)
    system_name=Windows
    triple_os=windows-gnu
    ;;
freebsd)
    system_name=FreeBSD
    triple_os=freebsd
    ;;
netbsd)
    system_name=NetBSD
    triple_os=netbsd
    ;;
openbsd)
    system_name=OpenBSD
    triple_os=openbsd
    ;;
ios)
    system_name=Generic
    triple_os=ios17.4
    if [ "$abi" = simulator ]; then triple_os=ios17.4-simulator; fi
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
ios) compile_target=$target.17.4 ;;
macos) compile_target=$target.11.0 ;;
*) compile_target=$target ;;
esac
if [ "$os" = linux ] && [ "$abi" = none ]; then
    compile_target=$arch-linux-musl
fi
if [ "$arch" = wasm32 ] || [ "$arch" = wasm64 ]; then
    compiler_triple=$compiler_arch-unknown-unknown
else
    compiler_triple=$compiler_arch-unknown-$triple_os
fi

work=$(mktemp -d "${TMPDIR:-/tmp}/tonic-capture-builtins.XXXXXX")
work=$(cd -P "$work" && pwd)
trap 'rm -rf "$work"' EXIT HUP INT TERM
mkdir -p "$work/wrappers" "$work/build"
native_work=$work
extension=sh
case $(uname -s) in
MINGW* | MSYS* | CYGWIN*)
    tonic=$(cygpath -aml "$tonic")
    llvm_source=$(cygpath -aml "$llvm_source")
    native_work=$(cygpath -aml "$work")
    extension=cmd
    ;;
esac
wrappers=$native_work/wrappers
build=$native_work/build
write_wrapper() {
    if [ "$extension" = cmd ]; then
        printf '@echo off\r\necho %%* | findstr /C:"-print-target-triple" >nul && echo %s&& exit /b 0\r\n"%s" %s %%*%s\r\n' \
            "$compiler_triple" "$tonic" "$1" "$2" >"$work/wrappers/$1.cmd"
    else
        # CMake links a program to identify the compiler, and compiler-rt to see the version of the linker. For either, tonic would
        # build the C and C++ libraries of the target.
        printf '#!/bin/sh\ncase " $* " in\n*" -print-target-triple "*) echo %s; exit ;;\n*CompilerId.c*) set -- -c "$@" ;;\n*" -Wl,--version "*) set -- -nostdlib "$@" ;;\nesac\nexec "%s" %s "$@"%s\n' \
            "$compiler_triple" "$tonic" "$1" "$2" >"$work/wrappers/$1.sh"
        chmod +x "$work/wrappers/$1.sh"
    fi
}
write_wrapper cc " -target $compile_target \"-ffile-prefix-map=$llvm_source=llvm-project\""
write_wrapper ar ""
write_wrapper ranlib ""

set -- cmake -S "$llvm_source/compiler-rt/lib/builtins" -B "$build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_SYSTEM_NAME="$system_name" \
    -DCMAKE_SYSTEM_PROCESSOR="$compiler_arch" \
    -DCMAKE_C_COMPILER="$wrappers/cc.$extension" \
    -DCMAKE_ASM_COMPILER="$wrappers/cc.$extension" \
    -DCMAKE_CXX_COMPILER="$wrappers/cc.$extension" \
    -DCMAKE_AR="$wrappers/ar.$extension" \
    -DCMAKE_RANLIB="$wrappers/ranlib.$extension" \
    -DCMAKE_C_COMPILER_WORKS=ON \
    -DCMAKE_CXX_COMPILER_WORKS=ON \
    -DCMAKE_ASM_COMPILER_WORKS=ON \
    -DCMAKE_DISABLE_FIND_PACKAGE_LLVM=ON \
    -DCOMPILER_RT_DEFAULT_TARGET_ONLY=ON \
    -DCOMPILER_RT_EXCLUDE_ATOMIC_BUILTIN=OFF \
    -DCMAKE_C_COMPILER_TARGET="$compiler_triple" \
    -DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY \
    -DCOMPILER_RT_OS_DIR=.
if [ "$abi" = android ]; then
    set -- "$@" -DANDROID=ON
fi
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
function unescape(path) {
    gsub(/\$:/, ":", path)
    return path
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
            if (path ~ /^[A-Za-z]:/) gsub(/\\/, "/", path)
            if (path !~ /^([A-Za-z]:)?\//) path = build_dir "/" path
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
        custom[unescape($2)] = unescape($6)
        next
    }
    if ($3 ~ /^(C|CXX|ASM)_COMPILER__/) {
        records++
        rec_output[records] = $2
        sub(/:$/, "", rec_output[records])
        rec_source[records] = unescape($4)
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
' "$work/build/build.ninja" >"$out"

case $target in
powerpc64le-linux-gnu)
    # Its long double is IEEE, and the sources in ppc/ are for IBM's.
    flags=$(awk 'NR == 1 { $1 = $2 = ""; sub(/^ +/, ""); print }' "$out")
    {
        grep -v ' ppc/' "$out"
        for source in addtf3 comparetf2 divtc3 divtf3 extenddftf2 extendsftf2 fixtfdi fixtfsi fixtfti fixunstfdi fixunstfsi fixunstfti \
            floatditf floatsitf floattitf floatunditf floatunsitf floatuntitf multc3 multf3 powitf2 subtf3 trunctfdf2 trunctfsf2; do
            echo "$source.c.o $source.c $flags"
        done
        echo "powerpc64le-kf.c.o pieces/powerpc64le-kf.c $flags"
    } >"$work/list"
    cp "$work/list" "$out"
    ;;
loongarch32-*)
    # As compiler-rt does for riscv32: the long double functions need a 128-bit integer.
    sed 's/^[^ ]*\.c\.o .*/& -fforce-enable-int128/' "$out" >"$work/list"
    cp "$work/list" "$out"
    ;;
esac
