#!/usr/bin/env bash
# usage: run.sh "<projects>" "<targets>" "<compilers>"; every cell gets one line in results/cells.txt
set -uo pipefail
. "$(dirname "$0")/common.sh"
cells=$W/results/cells.txt
: > "$cells"
wanted=0
# Python would find WSL's bash first on Windows.
shell=$BASH
[ "$host_os" != windows ] || shell=$(cygpath -m /usr/bin/bash.exe)
for project in $1; do
    for target in $2; do
        for compiler in $3; do
            wanted=$((wanted + 1))
            log=$W/results/$project/$target/$compiler
            mkdir -p "$log"
            started=$SECONDS
            "$PY" -B "$wide/limit.py" "${WIDE_BUILD_SECONDS:-5400}" "$shell" "$wide/cell.sh" build "$project" "$target" "$compiler" > "$log/build.log" 2>&1 < /dev/null
            status=$?
            built=$((SECONDS - started))
            tested=0
            detail=
            case $status in
            0)
                if [ "$(os_of "$target")" = "$host_os" ] && [ "${target%%-*}" = "$host_arch" ]; then
                    started=$SECONDS
                    "$PY" -B "$wide/limit.py" "${WIDE_TEST_SECONDS:-3000}" "$shell" "$wide/cell.sh" test "$project" "$target" "$compiler" > "$log/test.log" 2>&1 < /dev/null
                    status=$?
                    tested=$((SECONDS - started))
                    if [ $status -eq 0 ]; then result=passed; else result="tests-failed($status)"; fi
                else
                    result=built
                fi
                ;;
            78) result=unsupported detail=$(tail -1 "$log/build.log") ;;
            *) result="build-failed($status)" ;;
            esac
            cell=$W/cells/$project-$target-$compiler
            for file in "$cell"/result-* "$cell"/build/config.log "$cell"/src/config.log "$cell"/build/CMakeFiles/CMakeConfigureLog.yaml "$cell"/build/tests/test-suite.log \
                "$cell"/build/meson-logs/*.txt "$cell"/build/Testing/Temporary/LastTestsFailed.log "$cell"/src/test-suite.log; do
                [ -f "$file" ] && cp "$file" "$log/"
            done
            case $result in
            *failed*)
                echo "::group::$project $target $compiler $result"
                if [ -f "$log/test.log" ]; then tail -40 "$log/test.log"; else grep -nE 'error|Error|FAILED|undefined' "$log/build.log" | head -20; tail -25 "$log/build.log"; fi
                echo "::endgroup::"
                ;;
            esac
            printf '%s|%s|%s|%s|%s|%s|%s|%s\n' "$HOST" "$project" "$target" "$compiler" "$result" "$built" "$tested" "$detail" | tee -a "$cells"
            if [ "${WIDE_KEEP:-0}" != 1 ]; then rm -rf "$cell"; fi
        done
    done
done
[ "$(grep -c . "$cells")" -eq "$wanted" ] || { echo "run: $wanted cells wanted, $(grep -c . "$cells") written" >&2; exit 1; }
{ echo '| host | project | target | compiler | result | build s | test s | detail |'; echo '|---|---|---|---|---|---|---|---|'; sed 's/|/ | /g; s/^/| /; s/$/ |/' "$cells"; } >> "${GITHUB_STEP_SUMMARY:-/dev/null}"
