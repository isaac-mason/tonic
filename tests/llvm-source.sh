#!/bin/sh
set -eu
root=$(cd "$(dirname "$0")/.." && pwd)
. "$root/tools/llvm_source.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

upstream=$work/upstream
git init -q "$upstream"
git -C "$upstream" config user.name Test
git -C "$upstream" config user.email test@example.org
git -C "$upstream" config core.autocrlf false
for source in $llvm_sources; do
    mkdir -p "$upstream/$source/used"
    echo base > "$upstream/$source/used/file.txt"
    echo base > "$upstream/$source/other.txt"
done
git -C "$upstream" add .
git -C "$upstream" commit -qm fixture
git -C "$upstream" tag fixture
commit=$(git -C "$upstream" rev-parse HEAD)
echo next > "$upstream/llvm/other.txt"
git -C "$upstream" commit -qam next
git -C "$upstream" tag next
next=$(git -C "$upstream" rev-parse HEAD)

repo=$work/repo
mkdir -p "$repo/tools/pieces"
cp "$root/tools/llvm_source.sh" "$root/tools/stage-pieces.sh" "$repo/tools/"
cp "$root/bootstrap" "$root/cross" "$repo/"
cat > "$repo/tools/fetch.sh" <<'EOF'
extract_archive() { :; }
EOF
sed -e "s/^llvm_tag=.*/llvm_tag=fixture/" -e "s/^llvm_commit=.*/llvm_commit=$commit/" "$root/pins" > "$repo/pins"
printf 'llvm:compiler-rt/used llvm/used\nllvm:libunwind/used/file.txt llvm/unwind.txt\nllvm:libcxx/used/file.txt llvm/cxx.txt\n' > "$repo/tools/pieces/test.inputs"
source=$repo/llvm-project
git -c core.autocrlf=false clone -q "$upstream" "$source"
git -C "$source" config core.autocrlf false

fail() {
    echo "llvm-source: $*" >&2
    cat "$work/log" >&2
    exit 1
}

accept() {
    label=$1
    shift
    "$@" > "$work/log" 2>&1 || fail "$label was refused"
    echo "$label: ok"
}

refuse() {
    label=$1
    names=$2
    shift 2
    ! "$@" > "$work/log" 2>&1 || fail "$label was accepted"
    for name in $names; do
        grep -Fq "$name" "$work/log" || fail "$label did not name $name"
    done
    echo "$label: ok"
}

stage() {
    rm -rf "$work/lib"
    sh "$repo/tools/stage-pieces.sh" "$repo" "$work/lib" "$1"
}

checkout() {
    ( set -e; llvm_checkout "$source" "$1" "$2" )
}

git -C "$upstream" update-server-info
cat > "$work/server.py" <<'EOF'
import functools, http.server, sys, time

class Handler(http.server.SimpleHTTPRequestHandler):
    waits = 1
    def do_GET(self):
        if Handler.waits:
            Handler.waits -= 1
            time.sleep(20)
        super().do_GET()

server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), functools.partial(Handler, directory=sys.argv[1]))
print(server.server_port, flush=True)
server.serve_forever()
EOF
python3 -B "$work/server.py" "$upstream/.git" > "$work/port" 2> /dev/null &
server=$!
trap 'kill "$server" 2> /dev/null || :; rm -rf "$work"' EXIT
until [ -s "$work/port" ]; do sleep 0.1; done
git init -q "$work/slow"
git -C "$work/slow" remote add origin "http://127.0.0.1:$(cat "$work/port")/"
stalled() {
    ( dir=$work/slow; TONIC_STALL_SECONDS=2; llvm_download fetch origin tag fixture )
}
accept "a download that stands still once" stalled
grep -q "Operation too slow" "$work/log" || fail "a download that stood still is not named as one"
grep -q "git fetch failed after [2-9] seconds, trying again" "$work/log" || fail "the second try is not named"
grep -q "git fetch took [0-9]* seconds" "$work/log" || fail "the time of the download is not named"
kill "$server"

accept "clean checkout" checkout fixture "$commit"
accept "clean checkout again" checkout fixture "$commit"
accept "stage a clean checkout" stage "$source"
cmp "$source/libcxx/used/file.txt" "$work/lib/llvm/cxx.txt"

copy=$work/copy
mkdir "$copy"
cp -R "$source/compiler-rt" "$source/libunwind" "$source/libcxx" "$copy/"
accept "stage a clean copy" stage "$copy"
echo local >> "$copy/libcxx/used/file.txt"
refuse "stage a modified copy" "libcxx/used/file.txt" stage "$copy"
[ ! -e "$work/lib" ] || fail "a refused copy was staged"

echo local >> "$source/compiler-rt/used/file.txt"
echo local > "$source/compiler-rt/used/added.txt"
rm "$source/libunwind/used/file.txt"
echo local >> "$source/clang/other.txt"
all="compiler-rt/used/file.txt compiler-rt/used/added.txt libunwind/used/file.txt clang/other.txt"
refuse "modified checkout" "$all" checkout fixture "$commit"
refuse "modified checkout moved to another commit" "$all" checkout next "$next"
refuse "stage a modified checkout" "compiler-rt/used/file.txt compiler-rt/used/added.txt libunwind/used/file.txt" stage "$source"
[ ! -e "$work/lib" ] || fail "a refused checkout was staged"
[ "$(tail -n 1 "$source/clang/other.txt")" = local ] || fail "a refused checkout was changed"

mkdir "$work/bin"
for tool in cmake ninja; do
    printf '#!/bin/sh\necho "%s $*" >> "%s"\nexit 9\n' "$tool" "$work/tools-run" > "$work/bin/$tool"
    chmod +x "$work/bin/$tool"
done
mkdir -p "$work/build/stage1/compression"
. "$repo/pins"
echo "$zlib_sha256 $zstd_sha256" > "$work/build/stage1/compression/.pins"
refuse "bootstrap from a modified checkout" "$all" env PATH="$work/bin:$PATH" TONIC_BUILD="$work/build" sh "$repo/bootstrap"
[ ! -e "$work/tools-run" ] || fail "bootstrap built from a modified checkout"

git -C "$source" reset -q --hard
git -C "$source" clean -qfd
accept "clean checkout moved to another commit" checkout next "$next"

real=$(command -v git)
cat > "$work/bin/git" <<EOF
#!/bin/sh
for word in "\$@"; do
    case \$word in
    fetch | checkout)
        echo "\$word" >> "$work/downloads"
        if [ "\$(grep -cx "\$word" "$work/downloads")" -le "\$DROPPED" ]; then
            echo "error: RPC failed; HTTP 408" >&2
            exit 128
        fi
        ;;
    esac
done
exec "$real" "\$@"
EOF
printf '#!/bin/sh\necho "$1" >> "%s"\n' "$work/waits" > "$work/bin/sleep"
chmod +x "$work/bin/git" "$work/bin/sleep"
downloads() {
    rm -f "$work/downloads" "$work/waits"
    ( set -e; export DROPPED="$1" PATH="$work/bin:$PATH"; llvm_checkout "$source" "$2" "$3" )
}
accept "checkout after dropped downloads" downloads 2 fixture "$commit"
[ "$(sort "$work/downloads" | uniq -c | tr -s ' \n' ' ')" = " 3 checkout 3 fetch " ] || fail "dropped downloads were not repeated"
[ "$(tr '\n' ' ' < "$work/waits")" = "1 2 1 2 " ] || fail "dropped downloads were repeated without waiting"
refuse "checkout with no connection" "408" downloads 100 next "$next"
[ "$(sort "$work/downloads" | uniq -c | tr -s ' \n' ' ')" = " 7 fetch " ] || fail "a failed download did not stop the checkout"
echo "llvm-source: PASS"
