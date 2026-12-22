#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/pins"

test_only="sqlite box2d jq yaml curl"
failed=
for name in $(sed -n 's/^\([a-z0-9]*\)_.*/\1/p' "$root/pins" | LC_ALL=C sort -u); do
    case " $test_only " in *" $name "*) continue ;; esac
    eval "version=\${${name}_version:-\${${name}_sdk:-\${${name}_tag:-\${${name}_commit:-}}}}"
    version=${version#llvmorg-}
    if [ -z "$version" ]; then
        echo "notices: pins gives $name no version, SDK, tag or commit" >&2
        failed=1
    elif ! awk -v name="$name" -v version="$version" '
        /^[^ ]/ && index(tolower($0), name) { for (i = 2; i <= NF; i++) if ($i == version) found = 1 }
        END { exit !found }' "$root/NOTICES"; then
        echo "notices: NOTICES has no heading for $name $version" >&2
        failed=1
    fi
done

named=$(sh "$root/tools/licence_files.sh")
for licence in $named; do
    case $licence in
    lib/llvm/*) grep -Fxq "${licence#lib/}" "$root/tools/pieces/staged.txt" ;;
    *) [ -s "$root/$licence" ] ;;
    esac || { echo "notices: NOTICES names $licence, which is missing" >&2; failed=1; }
done
for licence in $(cd "$root" && find lib -type f \( -name 'COPYING*' -o -name '*LICENSE*' -o -name 'COPYRIGHT*' \
    -o -name 'DISCLAIMER*' -o -path '*/LICENSES/*' \)); do
    printf '%s\n' "$named" | grep -Fxq "$licence" || { echo "notices: NOTICES does not name $licence" >&2; failed=1; }
done

work=$(mktemp -d "${TMPDIR:-/tmp}/tonic-notices.XXXXXX")
trap 'rm -rf "$work"' EXIT
linux=$root/lib/libc/include/any-linux-any
if ! sh "$root/tools/linux_licences.sh" "$linux" "$root/lib/libc/include" "$work" || ! diff -r "$linux/LICENSES" "$work/LICENSES" >&2; then
    echo "notices: the texts in ${linux#"$root"/}/LICENSES are not those its headers name" >&2
    failed=1
fi
[ -z "$failed" ] || exit 1
echo "notices: PASS"
