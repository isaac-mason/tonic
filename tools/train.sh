#!/bin/sh
set -eu

root=$(cd "$(dirname "$0")/.." && pwd)
cd "$root"
. ./pins
. ./tests/host.sh
build=${TONIC_BUILD:-$root/build}
python=python3
exe=
case $host_os in
    macos) target=$host_arch-macos ;;
    linux) target=$host_arch-linux-musl ;;
    windows)
        target=$host_arch-windows-gnu
        exe=.exe
        root=$(cygpath -am "$root")
        build=$(cygpath -am "$build")
        ;;
    *) echo "train: unsupported host $host_os" >&2; exit 1 ;;
esac

llvm=$root/llvm-project
test "$(git -C "$llvm" rev-parse HEAD)" = "$llvm_commit"
tools=$build/stage1/llvm/bin
profdata=$tools/llvm-profdata$exe
stage=$build/instrument/$target
tonic=$stage/out/tonic$exe
work=$stage/training
out=$build/profiles
test -x "$profdata"
test -x "$tonic"
rm -rf "$work"
mkdir -p "$work" "$out"
export PYTHONDONTWRITEBYTECODE=1
host_libraries="-DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_LIBPFM=OFF"
if [ "$host_os" = windows ]; then
    # llvm/utils/release/build_llvm_release.bat:546-572. CMake probes are
    # outside the workload. Only the build of Sema.cpp and its prerequisites
    # contribute to the profile.
    workload=tools/clang/lib/Sema/CMakeFiles/obj.clangSema.dir/Sema.cpp.obj
    export LLVM_PROFILE_FILE="$work/configure-%4m.profraw"
    # shellcheck disable=SC2086
    cmake -G Ninja -S "$llvm/llvm" -B "$work/train" $host_libraries \
        -DCMAKE_BUILD_TYPE=Release -DLLVM_ENABLE_PROJECTS=clang -DCLANG_ENABLE_CIR=OFF \
        -DLLVM_TARGETS_TO_BUILD=Native -DLLVM_ENABLE_RPMALLOC=ON \
        "-DCMAKE_C_COMPILER=$tonic;cc;-target;$target" \
        "-DCMAKE_CXX_COMPILER=$tonic;c++;-target;$target" \
        "-DCMAKE_ASM_COMPILER=$tonic;cc;-target;$target" \
        "-DCMAKE_AR=$tools/llvm-ar.exe" "-DCMAKE_RANLIB=$tools/llvm-ranlib.exe" \
        "-DCMAKE_RC_COMPILER=$tools/llvm-rc.exe" -DCMAKE_LINK_DEPENDS_USE_LINKER=OFF
    rm -f "$work"/configure-*.profraw
    export LLVM_PROFILE_FILE="$work/sema-%4m.profraw"
    cmake --build "$work/train" --target "$workload" -j "${TONIC_JOBS:-4}"
    "$profdata" merge -output="$work/clang.profdata" "$work"/sema-*.profraw
else
    workload=clang/utils/perf-training
    # Keep the failing command visible after a verbose LLVMSupport build.
    "$python" "$llvm/llvm/utils/lit/lit.py" -sv -j 2 --param output_limit=1048576 \
        --param llvm="$llvm" --param tonic="$tonic" --param target="$target" \
        --param tools="$tools" --param work="$work" --param jobs="${TONIC_JOBS:-6}" \
        --param host_libraries="$host_libraries" tools/training
    "$python" "$llvm/clang/utils/perf-training/perf-helper.py" merge \
        "$profdata" "$work/clang.profdata" "$work"
fi
"$profdata" show "$work/clang.profdata" > "$work/counts"
cat "$work/counts"
"$profdata" show --all-functions --counts --text "$work/clang.profdata" | awk -f tools/profile-paths.awk
grep -q '^Instrumentation level: IR' "$work/counts"
grep -Eq '^Maximum function count: [1-9]' "$work/counts"
(cd "$work" && cmake -E tar cJf "$out/$target.tar.xz" '--mtime=2000-01-01 00:00:00 UTC' -- clang.profdata)
{
    echo "target $target"
    echo "llvm $llvm_commit"
    echo "source $(git rev-parse HEAD)"
    echo "seed $(digest "$build/stage1/out/tonic$exe")"
    echo "instrumented $(digest "$tonic")"
    echo "workload $workload"
    echo "sha256 $(digest "$work/clang.profdata")"
    if [ -n "${TONIC_SEED_RUN:-}" ]; then
        echo "seed-run $TONIC_SEED_RUN"
    fi
    if [ -n "${GITHUB_RUN_ID:-}" ]; then
        echo "run $GITHUB_SERVER_URL/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID"
    fi
} > "$out/$target.txt"
cat "$out/$target.txt"
mkdir "$work/verify"
tools/profile.sh "$out" "$target" "$llvm_commit" "$work/verify"
cmp "$work/clang.profdata" "$work/verify/clang.profdata"
