#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
root=$(cd "$(dirname "$0")/../.." && pwd)
. "$root/pins"
. "$root/tools/fetch.sh"
output=${2:-$(mktemp -d)}
mkdir -p "$output"
output=$(cd "$output" && pwd)
projects=${TONIC_REAL_PROJECTS:-"zstd sqlite box2d"}
targets=${TONIC_REAL_TARGETS:-"aarch64-macos x86_64-macos x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu.2.28 aarch64-linux-gnu.2.38 x86_64-windows-gnu aarch64-windows-gnu"}
duration=${TONIC_REAL_SECONDS:-20}
jobs=${TONIC_REAL_JOBS:-4}
docker_image=${TONIC_REAL_IMAGE:-ubuntu:24.04}

fetch_source() {
    source_name=$1
    source_file=$2
    fetch_archive "$2" "$3" "$4"
    source_directory=$output/source/$source_name
    if [ ! -f "$source_directory.done" ]; then
        rm -rf "$source_directory"
        mkdir -p "$source_directory"
        case $source_file in
        *.zip) unzip -q "${TONIC_BUILD:-$root/build}/upstream/$source_file" -d "$source_directory" ;;
        *) tar -xzf "${TONIC_BUILD:-$root/build}/upstream/$source_file" -C "$source_directory" ;;
        esac
        : > "$source_directory.done"
    fi
    sources=$source_directory/$(ls "$source_directory")
}

trailing_flags() {
    case $1 in
    *macos*) echo -g0 ;;
    esac
}

make_tools() {
    target=$1
    bin=$output/tools/$target
    mkdir -p "$bin"
    for tool in cc ar ranlib; do
        case $tool in
        cc) printf '#!/bin/sh\nexec "%s" cc -target %s "$@" %s\n' "$tonic" "$target" "$(trailing_flags "$target")" > "$bin/$tool" ;;
        *) printf '#!/bin/sh\nexec "%s" %s "$@"\n' "$tonic" "$tool" > "$bin/$tool" ;;
        esac
        chmod +x "$bin/$tool"
    done
}

platform_of() {
    case $1 in
    x86_64-linux*) echo linux/amd64 ;;
    aarch64-linux*) echo linux/arm64 ;;
    esac
}

run_on() {
    target=$1
    directory=$2
    shift 2
    case $target in
    aarch64-macos)
        [ "$(uname -s)-$(uname -m)" = Darwin-arm64 ] || return 77
        (cd "$directory" && "$@")
        ;;
    x86_64-macos)
        [ "$(uname -s)" = Darwin ] || return 77
        (cd "$directory" && arch -x86_64 "$@")
        ;;
    *-linux-*)
        docker run --rm --platform "$(platform_of "$target")" -v "$output:$output" -w "$directory" "$docker_image" "$@"
        ;;
    *) return 77 ;;
    esac
}

report() {
    project=$1
    target=$2
    status=$3
    case $status in
    0) result=passed ;;
    77) result=built ;;
    *) result="failed($status)" ;;
    esac
    printf '%s %s %s\n' "$project" "$target" "$result"
}

extension_of() {
    case $1 in
    *windows*) echo .exe ;;
    esac
}

libraries_of() {
    case $1 in
    *windows*) echo "-lm" ;;
    *) echo "-lm -lpthread" ;;
    esac
}

zstd_target() {
    target=$1
    work=$output/zstd/$target
    rm -rf "$work"
    mkdir -p "$work"
    cp -R "$sources/." "$work/"
    extension=$(extension_of "$target")
    bin=$output/tools/$target
    system=Linux
    case $target in
    *macos*) system=Darwin ;;
    *windows*) system=MSYS_NT ;;
    esac
    if ! make -C "$work/tests" -j "$jobs" fuzzer zstreamtest CC="$bin/cc" AR="$bin/ar" RANLIB="$bin/ranlib" UNAME=$system TARGET_SYSTEM=$system EXT="$extension" > "$work/build.log" 2>&1; then
        report zstd "$target" 1
        return
    fi
    status=0
    run_on "$target" "$work/tests" "./fuzzer$extension" -T"${duration}s" > "$work/fuzzer.log" 2>&1 || status=$?
    if [ $status -eq 0 ]; then
        run_on "$target" "$work/tests" "./zstreamtest$extension" -T"${duration}s" > "$work/zstreamtest.log" 2>&1 || status=$?
    fi
    report zstd "$target" $status
}

sqlite_target() {
    target=$1
    work=$output/sqlite/$target
    rm -rf "$work"
    mkdir -p "$work"
    extension=$(extension_of "$target")
    bin=$output/tools/$target
    libraries=$(libraries_of "$target")
    cp "$sqlite_sources"/test/fuzzdata*.db "$work/"
    options="-O2 -I$sqlite_amalgamation -I$sqlite_sources/test -I$sqlite_sources/ext/recover"
    fuzz_options=$(sed -n '/^FUZZCHECK_OPT += \\$/,/^$/p' "$sqlite_sources/main.mk" | grep -o -e '-D[A-Za-z_0-9]*\(=[^ ]*\)\?' | sed 's/""/\\"\\"/' | tr '\n' ' ')
    set -f
    if ! "$bin/cc" $options $fuzz_options -DSQLITE_PRIVATE= \
        "$sqlite_amalgamation/sqlite3.c" "$sqlite_sources/test/fuzzcheck.c" "$sqlite_sources/test/ossfuzz.c" "$sqlite_sources/test/fuzzinvariants.c" \
        "$sqlite_sources/ext/recover/dbdata.c" "$sqlite_sources/ext/recover/sqlite3recover.c" "$sqlite_sources/test/vt02.c" \
        "$sqlite_sources/ext/misc/base64.c" "$sqlite_sources/ext/misc/base85.c" "$sqlite_sources/ext/misc/completion.c" \
        "$sqlite_sources/ext/misc/decimal.c" "$sqlite_sources/ext/misc/diskused.c" "$sqlite_sources/ext/misc/ieee754.c" \
        "$sqlite_sources/ext/misc/randomjson.c" "$sqlite_sources/ext/misc/regexp.c" "$sqlite_sources/ext/misc/series.c" \
        "$sqlite_sources/ext/misc/shathree.c" "$sqlite_sources/ext/misc/sha1.c" "$sqlite_sources/ext/misc/stmtrand.c" \
        "$sqlite_sources/ext/misc/strdup.c" -o "$work/fuzzcheck$extension" $libraries > "$work/build.log" 2>&1; then
        set +f
        report sqlite "$target" 1
        return
    fi
    if ! "$bin/cc" -O2 -DSQLITE_OS_KV_OPTIONAL -I"$sqlite_amalgamation" "$sqlite_sources/test/speedtest1.c" "$sqlite_amalgamation/sqlite3.c" \
        -o "$work/speedtest1$extension" $libraries >> "$work/build.log" 2>&1; then
        set +f
        report sqlite "$target" 1
        return
    fi
    set +f
    status=0
    run_on "$target" "$work" "./fuzzcheck$extension" fuzzdata1.db fuzzdata2.db fuzzdata3.db fuzzdata4.db fuzzdata5.db fuzzdata6.db fuzzdata7.db fuzzdata8.db > "$work/fuzzcheck.log" 2>&1 || status=$?
    if [ $status -eq 0 ]; then
        run_on "$target" "$work" "./speedtest1$extension" --verify --size 20 > "$work/speedtest1.log" 2>&1 || status=$?
    fi
    report sqlite "$target" $status
}

box2d_target() {
    target=$1
    work=$output/box2d/$target
    rm -rf "$work"
    mkdir -p "$work"
    bin=$output/tools/$target
    system=Linux
    case $target in
    *macos*) system=Darwin ;;
    *windows*) system=Windows ;;
    esac
    processor=${target%%-*}
    cat > "$work/toolchain.cmake" <<TOOLCHAIN
set(CMAKE_SYSTEM_NAME $system)
set(CMAKE_SYSTEM_PROCESSOR $processor)
set(CMAKE_C_COMPILER $bin/cc)
set(CMAKE_AR $bin/ar)
set(CMAKE_RANLIB $bin/ranlib)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
TOOLCHAIN
    if ! cmake -S "$sources" -B "$work/build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$work/toolchain.cmake" -DCMAKE_BUILD_TYPE=Release \
        -DBOX2D_UNIT_TESTS=ON -DBOX2D_SAMPLES=OFF -DBOX2D_BENCHMARKS=OFF -DBOX2D_DOCS=OFF > "$work/build.log" 2>&1 ||
        ! cmake --build "$work/build" --target test -j "$jobs" >> "$work/build.log" 2>&1; then
        report box2d "$target" 1
        return
    fi
    status=0
    run_on "$target" "$work/build/bin" "./test$(extension_of "$target")" > "$work/test.log" 2>&1 || status=$?
    report box2d "$target" $status
}

for project in $projects; do
    case $project in
    zstd)
        fetch_source zstd "zstd-$zstd_version.tar.gz" "$zstd_sha256" "$(archive_url zstd "$zstd_version")"
        ;;
    sqlite)
        fetch_source sqlite-source "sqlite-src-$sqlite_version.zip" "$sqlite_sha256" "$(archive_url sqlite "$sqlite_version")"
        sqlite_sources=$sources
        fetch_source sqlite-amalgamation "sqlite-amalgamation-$sqlite_amalgamation_version.zip" "$sqlite_amalgamation_sha256" "$(archive_url sqlite_amalgamation "$sqlite_amalgamation_version")"
        sqlite_amalgamation=$sources
        ;;
    box2d)
        fetch_source box2d "box2d-$box2d_version.tar.gz" "$box2d_sha256" "$(archive_url box2d "$box2d_version")"
        ;;
    esac
    for target in $targets; do
        make_tools "$target"
        "${project}_target" "$target"
    done
done
