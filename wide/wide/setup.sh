#!/usr/bin/env bash
set -eo pipefail
. "$(dirname "$0")/common.sh"
projects=$1
targets=$2
compilers=$3
mkdir -p "$W/bin" "$W/results"

need_mingw=
case " $targets " in *windows*) need_mingw=1 ;; esac

if [ "$host_os" = linux ]; then
    sudo apt-get update -qq
    packages="ninja-build nasm autoconf automake libtool dejagnu musl musl-tools file zstd"
    case " $targets " in *aarch64-linux-gnu*) [ "$host_arch" = aarch64 ] || packages="$packages g++-aarch64-linux-gnu" ;; esac
    # shellcheck disable=SC2086
    sudo apt-get install -y -qq $packages > "$W/apt.log" 2>&1 || { tail -30 "$W/apt.log"; exit 1; }
    "$PY" -m venv "$W/venv"
    "$W/venv/bin/pip" -q install 'meson==1.9.1'
    ln -sf "$W/venv/bin/meson" "$W/bin/meson"
elif [ "$host_os" = macos ]; then
    for tool in ninja nasm autoconf automake dejagnu; do
        case $tool in dejagnu) command=runtest ;; *) command=$tool ;; esac
        command -v "$command" > /dev/null || brew install -q "$tool"
    done
    "$PY" -m venv "$W/venv"
    "$W/venv/bin/pip" -q install 'meson==1.9.1'
    ln -sf "$W/venv/bin/meson" "$W/bin/meson"
else
    pacman -Sy --noconfirm --needed make perl autotools dejagnu diffutils patch > "$W/pacman.log" 2>&1 || { tail -30 "$W/pacman.log"; exit 1; }
    "$PY" -m pip install -q 'meson==1.9.1' ninja
    case $projects in *dav1d*)
        curl -fsSL --retry 5 -o "$W/nasm.zip" https://www.nasm.us/pub/nasm/releasebuilds/2.16.03/win64/nasm-2.16.03-win64.zip
        (cd "$W" && cmake -E tar xf nasm.zip && cp nasm-2.16.03/nasm.exe "$W/bin/") ;;
    esac
fi

case $projects in *go*)
    case $host_os in macos) go_os=darwin ;; *) go_os=$host_os ;; esac
    case $host_arch in x86_64) go_arch=amd64 ;; *) go_arch=arm64 ;; esac
    unpack "go-$go_os-$go_arch" "$W/go"
    ;;
esac

if [ -n "$need_mingw" ]; then
    case $host_os in
    linux) unpack "mingw-linux-$host_arch" "$M" ;;
    windows) unpack "mingw-windows-$host_arch" "$M" ;;
    esac
    [ ! -d "$M" ] || "$M/bin/clang$exe" --version
fi

case " $compilers " in *" clang "*)
    case $host_os in
    linux)
        fetch "llvm-linux-$host_arch"
        mkdir -p "$L"
        top=$(basename "$archive" .tar.zst)
        zstd -dc --long=30 "$archive" | tar xf - -C "$L" --strip-components=1 --wildcards \
            "$top/bin/clang" "$top/bin/clang++" "$top/bin/clang-23" "$top/bin/clang-scan-deps" "$top/bin/lld" "$top/bin/ld.lld" \
            "$top/bin/llvm-ar" "$top/bin/llvm-ranlib" "$top/bin/llvm-nm" "$top/bin/llvm-strip" "$top/bin/llvm-objcopy" "$top/bin/llvm-objdump" "$top/bin/llvm-readobj" "$top/bin/llvm-readelf" \
            "$top/lib/clang" "$top/include/c++" "$top/include/*-linux-gnu*" "$top/lib/*-linux-gnu*/libc++*" "$top/lib/*-linux-gnu*/libunwind*"
        rm "$archive"
        "$L/bin/clang" --version
        case " $targets " in *musl*)
            for target in $targets; do
                case $target in *musl) ;; *) continue ;; esac
                arch=${target%%-*}
                rootfs=$W/alpine-$arch
                [ -d "$rootfs" ] && continue
                platform=linux/amd64
                [ "$arch" = x86_64 ] || platform=linux/arm64
                mkdir -p "$rootfs"
                docker run --rm --platform linux/$([ "$host_arch" = x86_64 ] && echo amd64 || echo arm64) -v "$rootfs:/out" alpine:3.22 sh -c \
                    "mkdir -p /out/etc/apk && cp -r /etc/apk/keys /etc/apk/repositories /out/etc/apk/ && apk --arch $arch --root /out --initdb --no-scripts --allow-untrusted add g++ musl-dev linux-headers && chown -R $(id -u):$(id -g) /out" > "$W/alpine-$arch.log" 2>&1 || { tail -20 "$W/alpine-$arch.log"; exit 1; }
                echo "alpine sysroot for $arch from $platform packages"
            done ;;
        esac
        ;;
    macos)
        run=50973617097
        mkdir -p "$L"
        gh run download "$run" --repo "$GITHUB_REPOSITORY" --name "clang-$HOST" --dir "$L"
        (cd "$L" && tar -xf clang.tar && mkdir -p bin && if [ -f clang ]; then mv clang bin/; fi && ln -sf clang bin/clang++)
        "$L/bin/clang" --version
        ;;
    esac ;;
esac

if [ "$host_os" = linux ]; then
    loader=/lib/ld-musl-$host_arch.so.1
    if [ -d "$W/alpine-$host_arch" ]; then
        printf '%s\n' /lib /usr/lib "$W/alpine-$host_arch/lib" "$W/alpine-$host_arch/usr/lib" | sudo tee "/etc/ld-musl-$host_arch.path" > /dev/null
        sudo cp "$(readlink -f "$W/alpine-$host_arch/lib/ld-musl-$host_arch.so.1")" "$W/ld-musl" && sudo cp "$W/ld-musl" "$loader"
    fi
    ls -l "$loader" || true
fi

case $projects in *cxx* | *rusqlite*)
    for target in $targets; do
        rustup target add "$("$wide/names.sh" rust "$target")"
    done
    rustc --version ;;
esac
cmake --version | head -1
ninja --version
