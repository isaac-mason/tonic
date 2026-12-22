set -eu

url=$1
tag=$2
commit=$3
out=$4

work=$(mktemp -d "${TMPDIR:-/tmp}/tonic.XXXXXX")
trap 'rm -rf "$work"' EXIT
git -c advice.detachedHead=false clone -q --depth 1 --branch "$tag" "$url" "$work/linux"
if [ "$(git -C "$work/linux" rev-parse HEAD)" != "$commit" ]; then
    echo "$tag is not $commit" >&2
    exit 1
fi

for architecture in arc arm arm64 csky hexagon m68k loongarch mips powerpc riscv s390 sparc x86 xtensa; do
    make -C "$work/linux" -s ARCH="$architecture" INSTALL_HDR_PATH="$work/headers/$architecture" headers_install > /dev/null
    if [ ! -d "$work/headers/$architecture/include" ]; then
        echo "headers_install failed for $architecture" >&2
        exit 1
    fi
done

c++ -std=c++17 -O1 -o "$work/update_linux_headers" "$(cd "$(dirname "$0")" && pwd)/update_linux_headers.cpp"
"$work/update_linux_headers" --search-path "$work/headers" --out "$work/result" 2> "$work/generator.log" || {
    tail -n 20 "$work/generator.log" >&2
    exit 1
}
sh "$(dirname "$0")/linux_licences.sh" "$work/linux" "$work/result" "$work/result/any-linux-any"
cp -R "$work/result"/. "$out"/
