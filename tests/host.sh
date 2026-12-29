host_system=$(uname -s)
host_machine=$(uname -m)
case $host_system in
Darwin) host_os=macos ;;
Linux) host_os=linux ;;
MINGW* | MSYS* | CYGWIN*)
    host_os=windows
    case $host_system in
    *-ARM64) host_machine=aarch64 ;;
    *) host_machine=${RUNNER_ARCH:-${PROCESSOR_ARCHITEW6432:-${PROCESSOR_ARCHITECTURE:-$host_machine}}} ;;
    esac
    ;;
*) host_os=unknown ;;
esac
case $host_machine in
arm64 | aarch64 | ARM64) host_arch=aarch64 ;;
x86_64 | AMD64 | amd64 | X64) host_arch=x86_64 ;;
*) host_arch=$host_machine ;;
esac

digest() {
    if command -v sha256sum > /dev/null 2>&1; then
        sha256sum < "$1" | cut -d' ' -f1
    else
        shasum -a 256 < "$1" | cut -d' ' -f1
    fi
}

copy_tree() {
    if [ "$host_os" = macos ]; then
        cp -cR "$1" "$2"
    else
        cp -R "$1" "$2"
    fi
}

names_runtime_source() {
    "$(command -v python3 || command -v python)" -B "$here/line-tables.py" "$2" "$1"
}

exports_only_runtime() {
    if "$tonic" cc -target "$target" "-fsanitize=$1" exports.c '-###' 2>&1 | grep -q '"-static"'; then return 0; fi
    "$tonic" cc -target "$target" -Wl,-s "-fsanitize=$1" exports.c -o "$output/exports-$target" || return 1
    "$tonic" cc -target "$target" -Wl,-s "-fsanitize=$1" -rdynamic exports.c -o "$output/exports-all-$target" || return 1
    if LC_ALL=C grep -aq own_function "$output/exports-$target"; then
        echo "$target $1: the program exports its own functions"
        return 1
    fi
    for name in own_function __sanitizer_print_stack_trace; do
        if ! LC_ALL=C grep -aq "$name" "$output/exports-all-$target"; then
            echo "$target $1: -rdynamic does not export $name"
            return 1
        fi
    done
}

target_os() {
    case $1 in
    *-ios*) echo ios ;;
    *-macos*) echo macos ;;
    *-windows*) echo windows ;;
    *-linux-android*) echo android ;;
    *-linux-*) echo linux ;;
    *) echo none ;;
    esac
}

target_platform() {
    case $1 in
    x86_64-*) echo linux/amd64 ;;
    aarch64-*) echo linux/arm64 ;;
    esac
}

host_sdk() {
    if [ "$host_os" = macos ] && [ "$(target_os "$1")" = macos ]; then xcrun --show-sdk-path; fi
}

sdk_options() {
    sdk=$(host_sdk "$1")
    echo "${sdk:+ -isysroot $sdk}"
}

target_image() {
    case $1 in
    *-linux-musl*) echo "${TONIC_MUSL_IMAGE:-alpine:3.20}" ;;
    *) echo "${TONIC_IMAGE:-ubuntu:24.04}" ;;
    esac
}

require_native() {
    ran=$1
    shift
    if [ "${TONIC_HOST:-$host_arch-$host_os}" != "$host_arch-$host_os" ]; then
        echo "host: detected $host_arch-$host_os on $TONIC_HOST" >&2
        return 1
    fi
    natives=0
    absent=0
    for candidate in $targets; do
        if [ "$(target_os "$candidate")" != "$host_os" ] || [ "${candidate%%-*}" != "$host_arch" ]; then continue; fi
        natives=$((natives + 1))
        for wanted in "$@"; do
            case "$ran " in
            *" $candidate/$wanted "*) ;;
            *)
                echo "host: $wanted for $candidate did not run and pass on this host" >&2
                absent=1
                ;;
            esac
        done
    done
    if [ "$natives" -eq 0 ]; then
        echo "host: no target in the list runs on $host_arch-$host_os" >&2
        return 1
    fi
    return "$absent"
}

run_target() {
    target=$1
    directory=$2
    shift 2
    os=$(target_os "$target")
    arch=${target%%-*}
    if [ "$os" = "$host_os" ]; then
        if [ "$arch" = "$host_arch" ]; then
            (cd "$directory" && "$@")
            return
        fi
        if [ "$host_arch" = aarch64 ] && [ "$arch" = x86_64 ]; then
            if [ "$os" = macos ]; then
                (cd "$directory" && arch -x86_64 "$@")
                return
            fi
            if [ "$os" = windows ]; then
                (cd "$directory" && "$@")
                return
            fi
        fi
    fi
    if [ "$os" = linux ] && [ "${TONIC_DOCKER:-$([ "$host_os" = macos ] && echo 1)}" = 1 ] && command -v docker > /dev/null 2>&1; then
        [ -n "$(target_platform "$target")" ] || return 77
        docker run --rm --platform "$(target_platform "$target")" -v "$output:$output" -w "$directory" "$(target_image "$target")" "$@"
        return
    fi
    return 77
}

make_sdk() {
    mkdir -p "$1/usr/include" "$1/usr/local/include" "$1/usr/lib" "$1/System/Library/Frameworks/Sample.framework/Headers"
    echo '{"CanonicalName":"macosx14.2","Version":"14.2","MaximumDeploymentTarget":"14.2.99","DefaultProperties":{"PLATFORM_NAME":"macosx"}}' > "$1/SDKSettings.json"
    echo 'int sample_function(void);' > "$1/System/Library/Frameworks/Sample.framework/Headers/Sample.h"
    echo 'int extra_function(void);' > "$1/usr/include/extra.h"
    while read -r file name symbols; do
        printf -- '--- !tapi-tbd\ntbd-version: 4\ntargets: [ x86_64-macos, arm64-macos ]\ninstall-name: %s\nexports:\n  - targets: [ x86_64-macos, arm64-macos ]\n    symbols: [ %s ]\n...\n' "$name" "$symbols" > "$1/$file"
    done <<'EOF'
System/Library/Frameworks/Sample.framework/Sample.tbd /System/Library/Frameworks/Sample.framework/Sample _sample_function
usr/lib/libextra.tbd /usr/lib/libextra.dylib _extra_function
usr/lib/libSystem.tbd /usr/lib/libSystem.B.dylib dyld_stub_binder, _only_in_sdk
EOF
    cat > "$2" <<'EOF'
#include <Sample/Sample.h>
#include <extra.h>
int only_in_sdk(void);
int main(void) { return sample_function() + extra_function() + only_in_sdk(); }
EOF
}
