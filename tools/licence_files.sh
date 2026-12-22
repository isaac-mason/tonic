set -eu

notices=$(cd "$(dirname "$0")/.." && pwd)/NOTICES
paths=$(tr -d '\r' < "$notices" | sed -n -e 's|^    \(LICENSE\)$|\1|p' -e 's|^    \(lib/[^ ]*\)$|\1|p' | LC_ALL=C sort -u)
[ -n "$paths" ] || { echo "licence_files: $notices names no licence" >&2; exit 1; }
printf '%s\n' "$paths"
