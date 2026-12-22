set -eu

linux=$1
headers=$2
out=$3

ids=$(find "$headers"/*-linux-any -type f ! -path '*/LICENSES/*' ! -name COPYING -exec grep -h 'SPDX-License-Identifier:' {} + |
    sed -e 's/.*SPDX-License-Identifier://' -e 's|\*/.*||' | tr -s '()\t\r ' '\n' | sed -e '/^$/d' -e '/^AND$/d' -e '/^OR$/d' -e '/^WITH$/d' | LC_ALL=C sort -u)
[ -n "$ids" ] || { echo "linux_licences: no header names a licence" >&2; exit 1; }
mkdir -p "$out/LICENSES"
cp "$linux/COPYING" "$out/COPYING"
for id in $ids; do
    file=$(cd "$linux" && grep -rlFx -e "Valid-License-Identifier: $id" -e "SPDX-Exception-Identifier: $id" LICENSES) ||
        { echo "linux_licences: Linux has no text for $id" >&2; exit 1; }
    mkdir -p "$out/${file%/*}"
    cp "$linux/$file" "$out/$file"
done
