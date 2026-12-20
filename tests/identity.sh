#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
. ./pins
. ./tools/llvm_source.sh
. ./tests/host.sh
build=${TONIC_BUILD:-$root/build/identity}
export TONIC_BUILD=$build
target=x86_64-linux-musl
host=$host_arch-$host_os
tools=$build/stage1/llvm
seed=$build/stage1/out/tonic
if [ "$host_os" = windows ]; then seed=$seed.exe; fi

case ${1:-} in
    --tools)
        llvm_checkout "$root/llvm-project" "$llvm_tag" "$llvm_commit" "$root/patches"
        cmake -S "$root/llvm-project/llvm" -B "$tools" -G Ninja \
            -DCMAKE_BUILD_TYPE=Release -DLLVM_ENABLE_PROJECTS=clang -DCLANG_ENABLE_CIR=OFF \
            -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF \
            -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF \
            -DLLVM_INCLUDE_DOCS=OFF -DCLANG_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_DOCS=OFF
        cmake --build "$tools" --target llvm-tblgen clang-tblgen llvm-ar llvm-ranlib llvm-rc
        ;;
    --build)
        test "$host" = "$2"
        tests/version.sh "$seed" "$host"
        tests/response.sh "$seed"
        start=$(date +%s)
        ./cross "$target"
        seconds=$(( $(date +%s) - start ))
        executable=$build/cross/$target/out/tonic
        sha=$(digest "$executable")
        test "${#sha}" = 64
        mkdir -p "$build/results"
        printf '%s %s %s %s %s %s\n' "$(git rev-parse HEAD)" "$host" x86_64-linux "$sha" "$seconds" "$TONIC_JOBS" \
            | tee "$build/results/$host.txt"
        ;;
    --compare)
        cd "$2"
        first=
        failed=0
        commit=$(git -C "$root" rev-parse HEAD)
        printf '| Builder | x86_64-linux-musl SHA-256 | Seconds | Jobs |\n|---|---|---:|---:|\n'
        for builder in aarch64-macos x86_64-macos aarch64-linux x86_64-linux aarch64-windows x86_64-windows; do
            if [ ! -s "$builder.txt" ] || [ "$(wc -l < "$builder.txt")" -ne 1 ] ||
               ! read -r revision reported output sha seconds jobs < "$builder.txt" ||
               [ "$revision" != "$commit" ] || [ "$reported" != "$builder" ] || [ "$output" != x86_64-linux ] ||
               ! printf '%s %s %s\n' "$sha" "$seconds" "$jobs" | grep -Eq '^[0-9a-f]{64} [0-9]+ [1-9][0-9]*$'; then
                printf '| %s | Missing or invalid build | | |\n' "$builder"
                failed=1
                continue
            fi
            printf '| %s | `%s` | %s | %s |\n' "$builder" "$sha" "$seconds" "$jobs"
            if [ -z "$first" ]; then first=$sha; fi
            if [ "$sha" != "$first" ]; then failed=1; fi
        done
        exit "$failed"
        ;;
    *)
        echo "usage: tests/identity.sh --tools | --build <host> | --compare <directory>" >&2
        exit 2
        ;;
esac
