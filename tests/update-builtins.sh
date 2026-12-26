#!/bin/sh
set -eu

source_root=$(cd -P "$(dirname "$0")/.." && pwd)
tonic=${TONIC_EXECUTABLE:-$source_root/build/stage1/out/tonic}
if [ ! -x "$tonic" ]; then
    echo "update-builtins: $tonic is missing; run ./bootstrap first, or set TONIC_EXECUTABLE" >&2
    exit 1
fi
tonic=$(cd -P "$(dirname "$tonic")" && pwd)/$(basename "$tonic")

work=$(mktemp -d "${TMPDIR:-/tmp}/tonic-update-builtins.XXXXXX")
work=$(cd -P "$work" && pwd)
trap 'rm -rf "$work"' EXIT HUP INT TERM
cp "$source_root/update" "$source_root/pins" "$work/"
mkdir -p "$work/tools" "$work/build"
cp "$source_root/tools/capture-builtins.sh" "$source_root/tools/stage-pieces.sh" \
    "$source_root/tools/llvm_source.sh" "$source_root/tools/fetch.sh" "$source_root/tools/source_lists.cmake" \
    "$source_root/tools/unbuilt-sources.txt" "$work/tools/"
cp -R "$source_root/tools/pieces" "$work/tools/pieces"
chmod +x "$work/update" "$work/tools/capture-builtins.sh" "$work/tools/stage-pieces.sh"
ln -s "${TONIC_LLVM_SOURCE:-$source_root/llvm-project}" "$work/llvm-project"
ln -s "$source_root/lib" "$work/lib"
ln -s "$source_root/src" "$work/src"
cd "$work"
. ./pins
mkdir -p host/lib/cmake/llvm
echo 'message(FATAL_ERROR "found the LLVM installed on the host")' > host/lib/cmake/llvm/LLVMConfig.cmake
export CMAKE_PREFIX_PATH="$work/host"
export ASMFLAGS=-DLEAK CFLAGS=-DLEAK CXXFLAGS=-DLEAK LC_ALL=en_US.UTF-8

fail() {
    echo "update-builtins: $*" >&2
    exit 1
}

run_check() {
    TONIC_EXECUTABLE="$tonic" TONIC_BUILD="$work/build" "$work/update" --check llvm
}

run_check > check-head.log
grep -Fxq "ok: llvm" check-head.log || {
    cat check-head.log >&2
    fail "update --check llvm did not pass on HEAD"
}
echo "case 1: update --check llvm passes on HEAD"

# Capturing every list takes minutes. Case 1 has shown what it gives, so only case 3 does it again.
cp -R tools/pieces captured
cp tools/capture-builtins.sh capture-builtins.orig
printf '#!/bin/sh\nwhile [ "$1" != --out ]; do shift; done\ncp "%s/captured/${2##*/}" "$2"\n' "$work" > capture-builtins.copy
cp capture-builtins.copy tools/capture-builtins.sh

list_file=tools/pieces/builtins-x86_64-linux-none.txt
cp "$list_file" list.orig
awk 'NR == 1 { sub(/ -O3 /, " -O2 ") } { print }' list.orig > "$list_file"
if run_check > mutant.log 2>&1 || grep -q '^ok:' mutant.log; then
    cat mutant.log >&2
    fail "update --check llvm accepted a changed builtins flag"
fi
grep -Fq "differs: tools/pieces/builtins-x86_64-linux-none.txt" mutant.log || {
    cat mutant.log >&2
    fail "mutant check did not name the changed builtins list"
}
grep -Fq -- " -O2 " mutant.log && grep -Fq -- " -O3 " mutant.log || {
    cat mutant.log >&2
    fail "mutant check did not print a diff"
}
echo "case 2: update --check llvm rejects one changed flag with a diff"

for list in tools/pieces/*.txt; do
    case $list in
    tools/pieces/mingw-*) ;;
    *) echo damaged > "$list" ;;
    esac
done
cp capture-builtins.orig tools/capture-builtins.sh
TONIC_EXECUTABLE="$tonic" TONIC_BUILD="$work/build" "$work/update" llvm "$llvm_tag"
cp capture-builtins.copy tools/capture-builtins.sh
for list in "$source_root"/tools/pieces/*.txt; do
    name=${list##*/}
    cmp "$list" "$work/tools/pieces/$name" || fail "update llvm did not regenerate $name"
done
cmp "$source_root/pins" "$work/pins" || fail "update llvm changed the pinned tag"
run_check > check-regenerated.log
grep -Fxq "ok: llvm" check-regenerated.log || {
    cat check-regenerated.log >&2
    fail "update --check llvm did not pass after regeneration"
}
echo "case 3: update llvm regenerates every list"

cp tools/pieces/asan.inputs asan.inputs.orig
printf 'llvm:no/such/input llvm/no/such/input\n' >> tools/pieces/asan.inputs
if run_check > missing-input.log 2>&1 || grep -q '^ok:' missing-input.log; then
    cat missing-input.log >&2
    fail "update --check llvm accepted a missing llvm input"
fi
grep -Fq "missing llvm input: no/such/input" missing-input.log || {
    cat missing-input.log >&2
    fail "missing llvm input was not named"
}
cp asan.inputs.orig tools/pieces/asan.inputs
echo "case 4: update --check llvm rejects a missing llvm input"

cp tools/pieces/asan-sources.txt asan-sources.orig
printf 'no-such-source.c\n' >> tools/pieces/asan-sources.txt
if run_check > missing-staged.log 2>&1 || grep -q '^ok:' missing-staged.log; then
    cat missing-staged.log >&2
    fail "update --check llvm accepted a missing staged source"
fi
grep -Fq "missing staged source: llvm/compiler-rt/lib/no-such-source.c" missing-staged.log || {
    cat missing-staged.log >&2
    fail "missing staged source was not named"
}
cp asan-sources.orig tools/pieces/asan-sources.txt

cp "$list_file" builtins.orig
printf 'no-such-builtin.c.o no-such-builtin.c -O2\n' >> "$list_file"
if run_check > missing-builtin.log 2>&1 || grep -q '^ok:' missing-builtin.log; then
    cat missing-builtin.log >&2
    fail "update --check llvm accepted a missing builtins source"
fi
grep -Fq "missing staged source: llvm/compiler-rt/lib/builtins/no-such-builtin.c" missing-builtin.log || {
    cat missing-builtin.log >&2
    fail "missing builtins source was not named"
}
cp builtins.orig "$list_file"
echo "case 5: update --check llvm rejects missing staged sources"

cp tools/pieces/staged.txt staged.orig
printf 'no/such/destination\n' >> tools/pieces/staged.txt
if run_check > staged.log 2>&1 || grep -q '^ok:' staged.log; then
    cat staged.log >&2
    fail "update --check llvm accepted a stale staged inventory"
fi
grep -Fq "differs: tools/pieces/staged.txt" staged.log || {
    cat staged.log >&2
    fail "stale staged inventory was not named"
}
cp staged.orig tools/pieces/staged.txt
echo "case 6: update --check llvm compares the staged inventory"

sed '/chrono/d' tools/pieces/libcxx-sources.txt > libcxx.short
cp tools/pieces/libcxx-sources.txt libcxx.orig
cp libcxx.short tools/pieces/libcxx-sources.txt
cp tools/pieces/profile-sources.txt profile.orig
sed '/WindowsMMap/d' profile.orig > tools/pieces/profile-sources.txt
cp tools/pieces/lsan-sources.txt tools/pieces/copied-sources.txt
echo 'tools/pieces/copied-sources.txt pieces/copied-sources.txt' >> tools/pieces/asan.inputs
LC_ALL=C sh tools/stage-pieces.sh --list > staged.new
cp staged.new tools/pieces/staged.txt
if run_check > lists.log 2>&1 || grep -q '^ok:' lists.log; then
    cat lists.log >&2
    fail "update --check llvm accepted a source list that is not upstream's"
fi
for message in "differs: tools/pieces/libcxx-sources.txt" "differs: tools/pieces/profile-sources.txt" "not generated: tools/pieces/copied-sources.txt"; do
    grep -Fq "$message" lists.log || {
        cat lists.log >&2
        fail "the check did not report '$message'"
    }
done
cp libcxx.orig tools/pieces/libcxx-sources.txt
cp profile.orig tools/pieces/profile-sources.txt
cp asan.inputs.orig tools/pieces/asan.inputs
cp staged.orig tools/pieces/staged.txt
rm tools/pieces/copied-sources.txt
cp tools/pieces/ubsan.inputs ubsan.orig
sed '/ubsan-cxx-sources/d' ubsan.orig > tools/pieces/ubsan.inputs
cp tools/pieces/staged.txt staged.orig
LC_ALL=C sh tools/stage-pieces.sh --list > staged.new
cp staged.new tools/pieces/staged.txt
if run_check > unstaged.log 2>&1 || ! grep -Fq "not staged: tools/pieces/ubsan-cxx-sources.txt" unstaged.log; then
    cat unstaged.log >&2
    fail "update --check llvm accepted a source list that no .inputs file stages"
fi
cp ubsan.orig tools/pieces/ubsan.inputs
cp staged.orig tools/pieces/staged.txt
echo "case 7: update --check llvm compares every source list with upstream's build files"

for directory in compiler-rt/lib libcxx/src libcxxabi/src libunwind/src; do
    mkdir -p "changed/$directory"
    cp -R "llvm-project/$directory/." "changed/$directory/"
done
mkdir generated
source_lists() {
    cmake "-DLLVM_SOURCE=$work/changed" "-DOUTPUT=$work/generated" -P tools/source_lists.cmake > source-lists.log 2>&1
}
source_lists || {
    cat source-lists.log >&2
    fail "source_lists rejected upstream's files"
}
for added in compiler-rt/lib/asan/asan_added.S compiler-rt/lib/tsan/rtl/tsan_rtl_added.S compiler-rt/lib/profile/added.c \
    compiler-rt/lib/ubsan/added.cc compiler-rt/lib/sanitizer_common/added.cpp libcxx/src/filesystem/added.cpp \
    libcxxabi/src/chrono.cpp libunwind/src/added.c; do
    : > "changed/$added"
    if source_lists || ! grep -Fxq "    $added" source-lists.log; then
        cat source-lists.log >&2
        fail "source_lists accepted $added, which nothing builds"
    fi
    rm "changed/$added"
done
cp tools/unbuilt-sources.txt unbuilt.orig
echo "libcxx/src/gone.cpp : no such file" >> tools/unbuilt-sources.txt
if source_lists || ! grep -Fxq "    libcxx/src/gone.cpp" source-lists.log; then
    cat source-lists.log >&2
    fail "source_lists accepted an exception that matches no file"
fi
echo "libcxx/src/new.cpp" | cat unbuilt.orig - > tools/unbuilt-sources.txt
if source_lists || ! grep -Fq "gives no path and reason" source-lists.log; then
    cat source-lists.log >&2
    fail "source_lists accepted an exception without a reason"
fi
cp unbuilt.orig tools/unbuilt-sources.txt
echo "case 8: source_lists rejects sources that nothing builds"

mkdir failing
cp -R update pins src tools failing/
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0="url.$work/changed.insteadOf" GIT_CONFIG_VALUE_0=https://github.com/llvm/llvm-project.git
fixture_git() {
    git -C changed -c user.name=fixture -c user.email=fixture@example.invalid -c commit.gpgsign=false -c tag.gpgsign=false "$@"
}
git init -q changed
fixture_git add -A -f
fixture_git commit -q -m old
fixture_git tag llvmorg-old
sed 's/ubsan_value\.cpp/ubsan_value.cpp ubsan_added.cpp/' changed/compiler-rt/lib/ubsan/CMakeLists.txt > ubsan.cmake
cp ubsan.cmake changed/compiler-rt/lib/ubsan/CMakeLists.txt
: > changed/compiler-rt/lib/ubsan/ubsan_added.cpp
fixture_git add -A -f
fixture_git commit -q -m new
fixture_git tag llvmorg-new
fixture_git config uploadpack.allowFilter true
old_commit=$(git -C changed rev-parse llvmorg-old)
new_commit=$(git -C changed rev-parse llvmorg-new)
(
    cd failing
    awk -F= -v commit="$old_commit" '$1 == "llvm_tag" { $0 = "llvm_tag=llvmorg-old" } $1 == "llvm_commit" { $0 = "llvm_commit=" commit } { print }' "$work/pins" > pins
    TONIC_EXECUTABLE="$tonic" TONIC_BUILD="$work/build" ./update llvm > update.log 2>&1 || {
        cat update.log >&2
        fail "update llvm failed on the fixture"
    }
    cp -R tools tools.orig
    cp pins pins.before
    for failure in generator staging; do
        for tag in llvmorg-old llvmorg-new; do
            awk 'NR == 1 { sub(/ -O3 /, " -O2 ") } { print }' "tools.orig/${list_file#tools/}" > "$list_file"
            cp -R tools/pieces "pieces.$failure.$tag"
            if [ "$failure" = generator ]; then
                awk '/^file\(REMOVE_RECURSE/ { print "message(FATAL_ERROR \"fixture failure\")" } { print }' tools.orig/source_lists.cmake > tools/source_lists.cmake
            else
                printf 'echo "fixture failure" >&2\nexit 1\n' > tools/stage-pieces.sh
            fi
            if TONIC_EXECUTABLE="$tonic" TONIC_BUILD="$work/build" ./update llvm "$tag" > failed.log 2>&1 ||
                ! grep -Fq "fixture failure" failed.log; then
                cat failed.log >&2
                fail "update llvm $tag did not report a failed $failure"
            fi
            diff -r "pieces.$failure.$tag" tools/pieces >&2 || fail "a failed $failure for $tag changed tools/pieces"
            cmp pins.before pins || fail "a failed $failure for $tag changed the pins"
            [ "$(git -C llvm-project rev-parse HEAD)" = "$old_commit" ] || fail "a failed $failure for $tag left llvm-project on another commit"
            [ -z "$(git -C llvm-project status --porcelain)" ] || fail "a failed $failure for $tag left changes in llvm-project"
            cp tools.orig/source_lists.cmake tools.orig/stage-pieces.sh tools/
        done
    done
    echo changed >> llvm-project/libunwind/src/CMakeLists.txt
    if TONIC_EXECUTABLE="$tonic" TONIC_BUILD="$work/build" ./update llvm llvmorg-new > failed.log 2>&1 ||
        [ "$(tail -n 1 llvm-project/libunwind/src/CMakeLists.txt)" != changed ]; then
        fail "update llvm discarded a change in llvm-project"
    fi
    git -C llvm-project checkout -q -- libunwind
    TONIC_EXECUTABLE="$tonic" TONIC_BUILD="$work/build" ./update llvm llvmorg-new > update.log 2>&1 || {
        cat update.log >&2
        fail "update llvm did not move to a new tag"
    }
    [ "$(git -C llvm-project rev-parse HEAD)" = "$new_commit" ] || fail "update llvm left llvm-project on the old tag"
    grep -Fxq "llvm_tag=llvmorg-new" pins && grep -Fxq "llvm_commit=$new_commit" pins || fail "update llvm did not pin the new tag"
    grep -Fxq ubsan/ubsan_added.cpp tools/pieces/ubsan-sources.txt || fail "update llvm did not list the new tag's source"
)
echo "case 9: a failed update llvm changes nothing"
sh -n "$work/tools/stage-pieces.sh" "$work/capture-builtins.orig" "$work/update"
echo "update-builtins: PASS"
