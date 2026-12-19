set -eu

url=$1
tag=$2
commit=$3
out=$4

work=$(mktemp -d)
git clone -q --depth 1 --branch "$tag" "$url" "$work/linux" 2> /dev/null
if [ "$(git -C "$work/linux" rev-parse HEAD)" != "$commit" ]; then
    echo "$tag is not $commit" >&2
    exit 1
fi

for architecture in arc arm arm64 csky hexagon m68k loongarch mips powerpc riscv s390 sparc x86 xtensa; do
    make -C "$work/linux" -s ARCH="$architecture" INSTALL_HDR_PATH="$work/headers/$architecture" headers_install > /dev/null 2>&1
    if [ ! -d "$work/headers/$architecture/include" ]; then
        echo "headers_install failed for $architecture" >&2
        exit 1
    fi
done

c++ -std=c++17 -O1 -o "$work/update_linux_headers" "$(cd "$(dirname "$0")" && pwd)/update_linux_headers.cpp"
"$work/update_linux_headers" --search-path "$work/headers" --out "$work/result" 2> /dev/null
cp -R "$work/result"/. "$out"/
rm -rf "$work"
