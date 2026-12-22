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
[ -z "$failed" ] || exit 1
echo "notices: PASS"
