set -u
T=$PWD/build/stage1/out/tonic
L=$PWD/build/stage1/out/lib
w=$RUNNER_TEMP
bad=
t() {
    limit=$1 name=$2
    shift 2
    echo "::group::$name (limit $limit)"
    timeout -k 20 "$limit" "$@"
    status=$?
    case $status in
    0) ;;
    124 | 137) echo "TIMEOUT $name after $limit"; bad="$bad $name" ;;
    *) echo "FAILED $name ($status)"; bad="$bad $name" ;;
    esac
    echo "::endgroup::"
    echo "DONE $name $(date -u +%T)"
}
rows() {
    ours="$(grep -lE '^diff --git a/(src/(command_line\.(cpp|h)|link.cpp|runtimes.cpp|pieces/unwind.cpp)|tools/pieces/(unwind.map|staged.txt|unwind.inputs|unwind.S)|tests/(cache-all.sh|link-defaults.sh|cxx.sh))' tests/faults/*.patch | sed 's|tests/faults/||;s|\.patch$||') cache-reuse hardening-mode thread-exit sanitizer-unwind"
    for row in $(printf '%s\n' $ours | sort -u); do
        line=$(grep -E "^$row +\|" tests/faults/table.txt)
        case $line in
        *tests/driver-options.sh*) kind=options ;;
        *tests/link-defaults.sh*) kind=defaults ;;
        *) kind=others ;;
        esac
        [ "$kind" != "$1" ] || echo "$row"
    done
}
faults() {
    t "$1" "faults: $(echo $2)" tests/faults/run.sh build/stage1/out build/stage1/llvm llvm-project "$w/faults" $2
}
case $1 in
core)
    t 10m six tests/thread-exit.sh "$T" "$w/six"
    t 10m flags bash thread-flags.sh
    t 10m mix bash thread-mix.sh
    t 10m old bash thread-old.sh
    t 45m defaults tests/link-defaults.sh "$T"
    ;;
libraries)
    t 30m cxx tests/cxx.sh "$T" "$w/cxx"
    t 15m glibc tests/glibc-symbols.sh "$T"
    for c in glibc glibc-stubs unwind; do t 15m "cache-$c" "tests/cache-$c.sh" "$T" "$L"; done
    t 60m cache-all tests/cache-all.sh "$T" "$L"
    ;;
programs)
    t 60m runtimes tests/runtimes.sh "$T" "$w/runtimes"
    t 20m projects-setup .github/scripts/build-systems.sh
    t 60m projects env TONIC_BUILD_SYSTEMS="cmake cargo cgo" TONIC_BUILD_SYSTEMS_REQUIRED="cmake cargo cgo" tests/build-systems/run.sh "$T" "$w/projects"
    t 60m upstream-tools tests/upstream/tools/build.sh "$T" llvm-project "$w/tools"
    t 20m driver tests/upstream/driver/run.sh "$T" llvm-project "$w/tools/bin" "$w/driver"
    t 90m bytes bash main-same.sh "$T" $(git rev-parse HEAD~3)
    ;;
scripts)
    git show HEAD~3:.github/workflows/stage1.yml > .github/workflows/stage1.yml
    t 25m scripts env -u TONIC_LLVM -u TONIC_JOBS .github/tests/run.sh
    ;;
own-rows) faults 120m "thread-exit sanitizer-unwind registered-frame runtime-flag-unwinder" ;;
options-[01]) faults 150m "$(rows options | awk -v n="${1#*-}" 'NR % 2 == n')" ;;
others) faults 150m "$(rows others)" ;;
defaults-[0-3]) faults 150m "$(rows defaults | awk -v n="${1#*-}" 'NR % 4 == n')" ;;
esac
echo "RESULT failed:$bad"
test -z "$bad"
