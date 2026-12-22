archive_file() {
    case $1 in
        sqlite) printf 'sqlite-src-%s.zip\n' "$2" ;;
        sqlite_amalgamation) printf 'sqlite-amalgamation-%s.zip\n' "$2" ;;
        *) printf '%s-%s.tar.gz\n' "$1" "$2" ;;
    esac
}

archive_sha256() {
    if command -v sha256sum > /dev/null 2>&1; then
        checksum=$(sha256sum < "$1") || return 1
    else
        checksum=$(shasum -a 256 < "$1") || return 1
    fi
    printf '%s\n' "${checksum%% *}"
}

fetch_archive() {
    file=$1
    sha256=$2
    url=$3
    directory=${TONIC_BUILD:-$root/build}/upstream
    mkdir -p "$directory" || return 1
    archive=$directory/$file
    candidate=$archive
    if [ ! -f "$archive" ]; then
        candidate=$archive.part
        if [ -n "${4:-}" ] && [ -n "$sha256" ]; then
            curl -fsSL --retry 1 --retry-all-errors --connect-timeout 20 -o "$candidate" "$url" ||
                curl -fsSL --retry 6 --retry-all-errors --connect-timeout 20 -o "$candidate" "$4" || return 1
        else
            curl -fsSL --retry 6 --retry-all-errors --connect-timeout 20 -o "$candidate" "$url" || return 1
        fi
    fi
    actual=$(archive_sha256 "$candidate") || return 1
    if [ "$actual" != "$sha256" ]; then
        echo "$file is $actual, pinned $sha256" >&2
        return 1
    fi
    if [ "$candidate" != "$archive" ]; then
        mv "$candidate" "$archive" || return 1
    fi
}

archive_url() {
    case $1 in
        zlib) printf 'https://github.com/madler/zlib/releases/download/v%s/zlib-%s.tar.gz\n' "$2" "$2" ;;
        zstd) printf 'https://github.com/facebook/zstd/releases/download/v%s/zstd-%s.tar.gz\n' "$2" "$2" ;;
        mimalloc) printf 'https://codeload.github.com/microsoft/mimalloc/tar.gz/%s\n' "$2" ;;
        sqlite) printf 'https://sqlite.org/%s/sqlite-src-%s.zip\n' "${sqlite_year:?}" "$2" ;;
        sqlite_amalgamation) printf 'https://sqlite.org/%s/sqlite-amalgamation-%s.zip\n' "${sqlite_year:?}" "$2" ;;
        curl) printf 'https://curl.se/download/curl-%s.tar.gz\n' "$2" ;;
        jq) printf 'https://github.com/jqlang/jq/releases/download/jq-%s/jq-%s.tar.gz\n' "$2" "$2" ;;
        yaml_cpp) printf 'https://github.com/jbeder/yaml-cpp/archive/refs/tags/yaml-cpp-%s.tar.gz\n' "$2" ;;
        box2d) printf 'https://github.com/erincatto/box2d/archive/refs/tags/v%s.tar.gz\n' "$2" ;;
    esac
}

extract_archive() {
    name=$1
    version=$2
    sha256=$3
    fetch_archive "$name-$version.tar.gz" "$sha256" "$(archive_url "$name" "$version")"
    if [ ! -f "$sources/$name-$version.done" ]; then
        rm -rf "${sources:?}/$name-$version"
        # GNU tar treats the colon in a Windows drive path as a remote host.
        tar -xzf - -C "$sources" < "$archive"
        : > "$sources/$name-$version.done"
    fi
}
