fetch_archive() {
    file=$1
    sha256=$2
    url=$3
    directory=${TONIC_BUILD:-$root/build}/upstream
    mkdir -p "$directory"
    archive=$directory/$file
    if [ ! -f "$archive" ]; then
        curl -fsSL --retry 6 --retry-all-errors --connect-timeout 20 -o "$archive.part" "$url"
        mv "$archive.part" "$archive"
    fi
    actual=$(shasum -a 256 "$archive" | cut -d' ' -f1)
    if [ "$actual" != "$sha256" ]; then
        echo "$file is $actual, pinned $sha256" >&2
        return 1
    fi
}

archive_url() {
    case $1 in
        zlib) printf 'https://github.com/madler/zlib/releases/download/v%s/zlib-%s.tar.gz\n' "$2" "$2" ;;
        zstd) printf 'https://github.com/facebook/zstd/releases/download/v%s/zstd-%s.tar.gz\n' "$2" "$2" ;;
    esac
}
