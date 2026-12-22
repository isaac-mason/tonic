#!/bin/sh
set -eu

. "$(cd "$(dirname "$0")" && pwd)/cache-common.sh"

names="libc++.a libc++abi.a"
expected="cxx shapes=7 a=3 caught=3 sum=1998"
case $host_os in
linux) host_target=$host_arch-linux-musl ;;
windows) host_target=$host_arch-windows-gnu ;;
*) host_target=$host_arch-$host_os ;;
esac
other_target=aarch64-macos
if [ "$host_target" = aarch64-macos ]; then other_target=x86_64-macos; fi
set -- c++ -target "$host_target" -O2 "$programs/cxx.cpp"

runs() {
    actual=$("$out/$1/program.exe" | tr -d '\r')
    if [ "$actual" != "$expected" ]; then
        echo "cache-cxx: $1 for $host_target printed '$actual', expected '$expected'" >&2
        exit 1
    fi
    echo "$1: $actual"
}

cold_links native 2 "$names" "$@"
runs native

if [ "$host_os" = macos ]; then
    # shellcheck disable=SC2046
    cached_link sdk "$@" $(sdk_options "$host_target")
    expect_pieces sdk 0 2 $names
    echo "sdk: a link that names an SDK reuses the pieces"
fi

cached_link abi cc -target "$other_target" -fsanitize=undefined "$hello_source"
expect_pieces abi 1 0 $names
expect_pieces abi 1 0 libc++abi.a
expect_pieces abi 0 0 libc++.a
echo "abi: a link that needs only the C++ ABI library builds only libc++abi.a"

printf '\n// cache-cxx source change\n' >> "$install/lib/llvm/libcxxabi/src/abort_message.cpp"
cached_link edited "$@"
expect_pieces edited 1 1 $names
expect_pieces edited 1 0 libc++abi.a
echo "edited: a change to abort_message.cpp rebuilds libc++abi.a"

move_install
moved_link edited "$names" "$@"
runs edited-moved
echo "cache-cxx: PASS"
