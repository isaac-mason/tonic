wide=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
: "${HOST:?}" "${W:?}"
host_arch=${HOST%%-*}
host_os=${HOST#*-}
PY=${PY:-$(command -v python3 || command -v python)}
jobs=${WIDE_JOBS:-$(nproc 2> /dev/null || sysctl -n hw.ncpu 2> /dev/null || echo 4)}
exe=
[ "$host_os" != windows ] || exe=.exe
M=$W/llvm-mingw
L=$W/llvm

os_of() {
    case $1 in *-macos*) echo macos ;; *-windows*) echo windows ;; *-linux*) echo linux ;; esac
}

sha() {
    if command -v sha256sum > /dev/null 2>&1; then sha256sum < "$1" | cut -d' ' -f1; else shasum -a 256 < "$1" | cut -d' ' -f1; fi
}

fetch() {
    local name file digest url
    read -r name file digest url < <(grep "^$1 " "$wide/sources.txt") || { echo "fetch: no source named $1" >&2; return 1; }
    archive=$W/archives/$file
    mkdir -p "$W/archives"
    if [ ! -f "$archive" ]; then
        curl -fsSL --retry 5 --retry-all-errors --connect-timeout 20 -o "$archive.part" "$url" || return 1
        [ "$(sha "$archive.part")" = "$digest" ] || { echo "fetch: $file is $(sha "$archive.part"), pinned $digest" >&2; return 1; }
        mv "$archive.part" "$archive"
    fi
}

unpack() {
    fetch "$1" || return 1
    rm -rf "$2" "$2.unpack"
    mkdir -p "$2.unpack"
    (cd "$2.unpack" && cmake -E tar xf "$archive") || return 1
    mv "$2.unpack"/* "$2"
    rm -rf "$2.unpack"
}
: "${WIDE_SDK:=}"
