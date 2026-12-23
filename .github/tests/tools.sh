#!/usr/bin/env bash
set -euo pipefail

repo=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/tonic-tools.XXXXXX")
tmp=$(cd "$tmp" && pwd)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/bin" "$tmp/llvm"
ln -s / "$tmp/D:"

cat > "$tmp/bin/uname" <<'EOF'
#!/bin/sh
echo MINGW64_NT-10.0
EOF
cat > "$tmp/bin/cygpath" <<'EOF'
#!/bin/sh
[ "$1" = -am ] || exit 1
echo "$FAKE_ROOT/D:$2"
EOF
cat > "$tmp/tool" <<'EOF'
#!/usr/bin/env bash
set -euo pipefail

for argument in "$@"; do
    case $argument in
    /list) option=/list ;;
    /out:*) option=/out: ;;
    *) continue ;;
    esac
    case ";${MSYS2_ARG_CONV_EXCL:-};" in
    *";$option;"*) ;;
    *) echo "Git Bash rewrites $argument" >> "$FAKE_ROOT/rewritten"; exit 1 ;;
    esac
    case $argument in
    /out:"$FAKE_ROOT"/D:/* | /out:[!/]* | /list) ;;
    *) echo "a Windows program cannot open $argument" >> "$FAKE_ROOT/rewritten"; exit 1 ;;
    esac
done
output=
while [ "$#" -gt 0 ]; do
    case $1 in
    /list) echo first.obj; exit ;;
    /out:*) output=${1#/out:} ;;
    -o | -l) output=$2; shift ;;
    -S) output=$3; shift 2 ;;
    -id) echo "$2" > "$3"; exit ;;
    esac
    shift
done
echo output > "$output"
EOF
chmod +x "$tmp/bin/uname" "$tmp/bin/cygpath" "$tmp/tool"
cp "$tmp/tool" "$tmp/tonic"
for name in dlltool lib objcopy; do cp "$tmp/tool" "$tmp/llvm/llvm-$name.exe"; done

export FAKE_ROOT=$tmp
status=0
PATH=$tmp/bin:$PATH "$repo/tests/tools.sh" "$tmp/tonic" "$tmp/results" "$tmp/llvm" || status=$?
if [ "$status" -ne 0 ]; then
    cat "$tmp/rewritten" >&2 || :
    echo "FAIL: tests/tools.sh on Windows exited $status" >&2
    exit 1
fi
grep -Fxq 'upstream equal' "$tmp/results/tools.txt"
echo "ok: tests/tools.sh passes its options through Git Bash unchanged"
