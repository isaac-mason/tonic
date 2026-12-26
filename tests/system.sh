#!/bin/sh
set -eu

tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
here=$(cd "$(dirname "$0")" && pwd)
. "$here/host.sh"
output=$(mktemp -d)
trap 'rm -rf "$output"' EXIT
cp "$here"/programs/system/* "$output"
cd "$output"
output=$PWD
native=$output
if [ "$host_os" = windows ]; then
    native=$(pwd -W)
    export MSYS2_ARG_CONV_EXCL=-ffile-prefix-map=
fi
printf 'embedded\n' > embedded.txt
printf '{\n  exported_by*;\n};\n' > exports.dynamic
echo '_exported_by*' > exports.list
for folder in one two; do
    mkdir -p "$folder/include"
    cp object.c "$folder"
    echo '#define OWN 7' > "$folder/include/own.h"
done

targets=${TONIC_SYSTEM_TARGETS:-"x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-macos.11.0 aarch64-macos.11.0 x86_64-windows-gnu aarch64-windows-gnu"}
common='-O2 -g -Wall -Wextra -Werror -ffp-contract=off -fno-stack-protector -fno-omit-frame-pointer -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -ffunction-sections -fdata-sections'
failures=0
passed=
fail() {
    echo "system: $*" >&2
    failures=$((failures + 1))
}
build() {
    "$tonic" "$@" 2> log || { fail "$target $program: $(head -n 5 log)"; return 1; }
}
run() {
    status=0
    run_target "$target" "$output" "./$1" > printed 2>&1 < /dev/null || status=$?
    if [ "$status" = 77 ]; then
        echo "$target $program built"
    elif [ "$status" = 0 ]; then
        echo "$target $program passed"
        passed="$passed $target/$program"
    else
        fail "$target $program exited with $status and printed '$(head -n 5 printed)'"
    fi
}

language() {
    build cc -target "$target" $common $machine -c archive_weak.c -o archive_weak.o || return 0
    build cc -target "$target" $common $machine -c strong.c -o strong.o || return 0
    build cc -target "$target" -c embed.S -o embed.o || return 0
    build c++ -target "$target" -std=c++20 -fno-exceptions -fno-rtti $common $machine -MD -MF language.d -c language.cpp -o language.o || return 0
    grep -q 'language.cpp' language.d || fail "$target language: the dependency file does not name the source"
    rm -f libweak.a
    build ar rcS libweak.a archive_weak.o || return 0
    build ranlib libweak.a || return 0
    build c++ -target "$target" -nostdlib++ "$strip" language.o embed.o strong.o libweak.a -o "language-$target$extension" || return 0
    run "language-$target$extension"
}
system() {
    # shellcheck disable=SC2086
    build cc -target "$target" $common $machine "$strip" "$os.c" $options -o "system-$target$extension" || return 0
    run "system-$target$extension"
}
sanitized() {
    build c++ -target "$target" -std=c++20 -fno-exceptions -fno-rtti -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
        -fno-sanitize-recover=undefined sanitized.cpp -o "sanitized-$target" || return 0
    while read -r mistake report; do
        status=0
        run_target "$target" "$output" "./sanitized-$target" "$mistake" > printed 2>&1 < /dev/null || status=$?
        if [ "$status" = 77 ]; then
            echo "$target sanitized built"
            return 0
        fi
        if ! grep -q "$report" printed || { [ "$mistake" = none ] && [ "$status" != 0 ]; } ||
            { [ "$mistake" != none ] && { [ "$status" = 0 ] || grep -q '^after$' printed; }; }; then
            fail "$target sanitized $mistake exited with $status and printed '$(head -n 5 printed)'"
            return 0
        fi
    done << 'EOF'
none after
overflow runtime error: signed integer overflow
freed AddressSanitizer: heap-use-after-free
EOF
    echo "$target sanitized passed"
    passed="$passed $target/sanitized"
}
vectors() {
    build cc -target "$target" $common vectors.c -o "vectors-$target$extension" || return 0
    run "vectors-$target$extension"
}
objects() {
    for folder in one two; do
        # shellcheck disable=SC2086
        (cd "$folder" && "$tonic" cc -target "$target" -O2 -g -ffreestanding -fbuiltin -nostdlibinc -isystem include \
            "-ffile-prefix-map=$native/$folder=/source" $machine -c "$native/$folder/object.c" -o object.o) 2> log ||
            { fail "$target objects: $(head -n 5 log)"; return 0; }
    done
    cmp one/object.o two/object.o || { fail "$target objects differ by their folder"; return 0; }
    LC_ALL=C grep -aq '/source' one/object.o || fail "$target objects do not name the mapped folder"
}

for target in $targets; do
    os=$(target_os "$target")
    extension=
    machine=
    strip=-Wl,--gc-sections
    case $target in
    *-linux-musl) options=-Wl,--wrap=syscall ;;
    *-linux-gnu) options='-DEXPORTED -Wl,--wrap=syscall -Wl,--dynamic-list=exports.dynamic' ;;
    *-macos*)
        options=-Wl,-exported_symbols_list,exports.list
        strip=-Wl,-dead_strip
        ;;
    *-windows-gnu)
        options='-lsynchronization -lntdll -ladvapi32'
        extension=.exe
        ;;
    esac
    case $target in aarch64-linux-*) machine=-mno-outline-atomics ;; esac
    for program in language system vectors; do "$program"; done
    if [ "$os" != windows ]; then
        program=sanitized
        sanitized
    fi
    case $target in
    *-linux-musl) machine="$machine -fPIE -fdirect-access-external-data" ;;
    *-windows-gnu) machine=-mno-incremental-linker-compatible ;;
    esac
    objects
done
for target in wasm32-freestanding wasm64-freestanding; do
    machine='-matomics -mbulk-memory'
    objects
done

wanted='language system vectors'
if [ "$host_os" != windows ]; then wanted="$wanted sanitized"; fi
# shellcheck disable=SC2086
require_native "$passed" $wanted || failures=$((failures + 1))
[ "$failures" = 0 ] || { echo "system: $failures failed" >&2; exit 1; }
echo 'system passed'
