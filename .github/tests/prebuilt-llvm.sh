#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
work=$(cd "$work" && pwd -P)
tree="$work/a tree"
build="$work/a build"
install=$build/stage1/llvm
prefix=$build/cross/x86_64-windows-gnu/prefix

mkdir -p "$tree/tools" "$work/bin" "$install/bin" "$install/lib" "$build/stage1/out" \
    "$build/stage1/compression" "$prefix/lib" "$prefix/include"
cp "$root/tools/llvm_tools.sh" "$tree/tools/"
cp "$root/bootstrap" "$root/cross" "$root/pins" "$tree/"
echo 'llvm_checkout() { :; }' > "$tree/tools/llvm_source.sh"
echo 'extract_archive() { :; }' > "$tree/tools/fetch.sh"
. "$root/pins"
echo "$zlib_sha256 $zstd_sha256" > "$build/stage1/compression/.pins"
echo "$zlib_sha256" > "$prefix/.zlib"
echo "$zstd_sha256" > "$prefix/.zstd"
touch "$prefix/lib/libz.a" "$prefix/lib/libzstd.a"
cat > "$work/bin/cmake" <<'EOF'
#!/bin/sh
echo "$*" >> "$CMAKE_LOG"
case "$*" in *tonic-build*) exit 9 ;; esac
directory=
targets=
while [ "$#" -gt 0 ]; do
    case $1 in
    -B | --build) directory=$2 ;;
    --target) shift; targets=$*; break ;;
    esac
    shift
done
mkdir -p "$directory/bin" "$LLVM_BIN"
touch "$directory/bin/clang-tblgen"
case $directory in *windows*) suffix=.exe ;; *) suffix= ;; esac
for target in $targets; do touch "$directory/bin/$target$suffix"; done
EOF
chmod +x "$work/bin/cmake"
export PATH="$work/bin:$PATH" TONIC_BUILD="$build" CMAKE_LOG="$work/log" LLVM_BIN="$install/bin"

fail() {
    echo "prebuilt-llvm: $*" >&2
    cat "$work/log" "$work/output" >&2
    exit 1
}

check() {
    script=$1
    marker=$2
    stamp=$3
    shift 3
    echo stale > "$stamp"
    : > "$work/log"
    ! TONIC_LLVM=prebuilt "$tree/$script" "$@" > "$work/output" 2>&1 || fail "$script accepted another LLVM"
    grep -Fq "does not match this checkout" "$work/output" || fail "$script did not name the mismatch"
    [ ! -s "$work/log" ] || fail "$script built LLVM"
    [ "$(cat "$stamp")" = stale ] || fail "$script changed the prebuilt LLVM"
    ! "$tree/$script" "$@" > "$work/output" 2>&1 || fail "$script did not reach the tonic build"
    grep -Fq "$marker/llvm-build" "$work/log" || fail "$script did not build LLVM"
    : > "$work/log"
    ! TONIC_LLVM=prebuilt "$tree/$script" "$@" > "$work/output" 2>&1 || fail "$script did not reach the tonic build"
    grep -Fq tonic-build "$work/log" || fail "$script refused a matching LLVM"
    ! grep -Fq "$marker/llvm-build" "$work/log" || fail "$script rebuilt a matching LLVM"
    grep -F tonic-build "$work/log" | grep -Fq -e "-DTONIC_PINNED_LLVM=ON" || fail "$script does not say that LLVM is pinned"
    echo "ok: $script uses a matching prebuilt LLVM and refuses any other"
}

check bootstrap stage1 "$install/.configuration"
for tool in llvm-tblgen clang-tblgen llvm-rc llvm-ar llvm-ranlib; do
    printf '#!/bin/sh\n' > "$install/bin/$tool"
    chmod +x "$install/bin/$tool"
done
printf '#!/bin/sh\nprintf "%%s\\n" "$@"\n' > "$build/stage1/out/tonic"
chmod +x "$build/stage1/out/tonic"
check cross x86_64-windows-gnu "$prefix/.llvm" x86_64-windows-gnu
"$build/cross/x86_64-windows-gnu/cc" -c x.c > "$work/arguments"
for map in "$tree=." "$tree/llvm-project=llvm-project" "$build/cross/x86_64-windows-gnu=build" "$build/upstream/sources=source"; do
    grep -Fxq -e "-ffile-prefix-map=$map" "$work/arguments" || fail "the compiler for cross does not map $map"
done
echo "ok: cross maps folders with spaces"
[ ! -d "$prefix/bin" ] || fail "cross stored tools without being asked"
printf '#!/bin/sh\n' > "$install/bin/llvm-libtool-darwin"
chmod +x "$install/bin/llvm-libtool-darwin"
for target in x86_64-windows-gnu x86_64-macos; do
    prefix=$build/cross/$target/prefix
    mkdir -p "$prefix/lib"
    echo "$zlib_sha256" > "$prefix/.zlib"
    echo "$zstd_sha256" > "$prefix/.zstd"
    touch "$prefix/lib/libz.a" "$prefix/lib/libzstd.a"
    rm -f "$prefix/.llvm"
    ! TONIC_KEEP_TOOLS=1 "$tree/cross" "$target" > "$work/output" 2>&1 || fail "cross finished without a compiler"
    suffix= extra=
    case $target in
    *windows*) suffix=.exe ;;
    *) extra="llvm-libtool-darwin llvm-nm" ;;
    esac
    for tool in llvm-tblgen clang-tblgen llvm-ar llvm-ranlib llvm-rc llvm-profdata $extra; do
        [ -f "$prefix/bin/$tool$suffix" ] || fail "cross did not store $tool for $target"
    done
    echo "ok: cross stores the LLVM tools for $target when asked"
done

echo profile > "$work/clang.profdata"
for target in x86_64-linux-musl aarch64-linux-gnu; do
    prefix=$build/cross/$target/prefix
    mkdir -p "$prefix/lib"
    echo "$zlib_sha256" > "$prefix/.zlib"
    echo "$zstd_sha256" > "$prefix/.zstd"
    touch "$prefix/lib/libz.a" "$prefix/lib/libzstd.a"
    : > "$work/log"
    ! TONIC_PROFDATA="$work/clang.profdata" "$tree/cross" "$target" > "$work/output" 2>&1 || fail "cross finished without a compiler"
    flags=$(grep -F "cross/$target/llvm-build" "$work/log" | grep -F -e "-DLLVM_PROFDATA_FILE=") || fail "$target has no profile"
    case $flags in *-DLLVM_ENABLE_LTO=Thin*) ;; *) fail "$target does not use ThinLTO" ;; esac
    case $flags in *FATLTO*) fail "$target compiles machine code that its link discards" ;; esac
    echo "ok: cross builds LLVM for $target as ThinLTO bitcode only"
done
