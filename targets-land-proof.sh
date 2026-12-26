set -u
T=$PWD/build/stage1/out/tonic
L=$PWD/build/stage1/out/lib
w=$RUNNER_TEMP
r=$w/results
mkdir -p "$r"
base=894b902874c209da6b8f68efdfa11c5f53ee2db3
bad=
t() {
    limit=$1 name=$2
    shift 2
    echo "::group::$name (limit $limit)"
    timeout -k 20 "$limit" "$@" > "$r/$name.txt" 2>&1
    status=$?
    cat "$r/$name.txt"
    echo "::endgroup::"
    case $status in
    0) ;;
    124 | 137) echo "TIMEOUT $name after $limit"; bad="$bad $name" ;;
    *) echo "FAILED $name ($status)"; bad="$bad $name" ;;
    esac
    echo "DONE $name $(date -u +%T)"
}
case $1 in
links)
    t 45m link-defaults tests/link-defaults.sh "$T"
    t 15m version tests/version.sh "$T"
    ;;
options)
    t 45m driver-options tests/driver-options.sh "$T"
    t 45m library-pairs tests/library-pairs.sh "$T"
    t 20m driver-jobs tests/driver-jobs.sh "$T"
    t 20m scan-deps python3 -B tests/scan-deps.py "$T"
    ;;
libraries)
    t 40m cxx tests/cxx.sh "$T" "$w/cxx"
    t 20m glibc-symbols tests/glibc-symbols.sh "$T"
    t 20m cache-mingw-imports tests/cache-mingw-imports.sh "$T" "$L"
    ;;
commands)
    t 20m clang tests/bar/clang.sh "$(uname -m)-linux" 50973617097 "$w/reference"
    t 60m commands python3 -B tests/upstream/commands.py "$T" "$(cat "$w/reference/path")"
    ;;
driver)
    t 60m upstream-tools tests/upstream/tools/build.sh "$T" llvm-project "$w/tools"
    t 30m upstream-driver tests/upstream/driver/run.sh "$T" llvm-project "$w/tools/bin" "$w/driver"
    ;;
scripts)
    git show HEAD~1:.github/workflows/stage1.yml > .github/workflows/stage1.yml
    t 30m scripts env -u TONIC_LLVM -u TONIC_JOBS .github/tests/run.sh
    ;;
time)
    cp -a build/stage1/out "$w/new"
    git ls-tree -r --name-only -z HEAD | xargs -0 rm -f
    git archive "$base" | tar -xf -
    git ls-tree -r --name-only -z "$base" | xargs -0 touch -h
    rm -rf build/stage1/out
    t 60m old-build env TONIC_KEEP_BUILD=1 ./bootstrap
    cp -a build/stage1/out "$w/old"
    git show HEAD:targets-land-time.py > "$w/time.py"
    t 30m time python3 -B "$w/time.py" "$w/new/tonic" "$w/old/tonic"
    ;;
esac
echo "RESULT failed:$bad"
test -z "$bad"
