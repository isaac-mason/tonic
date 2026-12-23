from pathlib import Path
p=Path("tests/faults/run.sh")
s=p.read_text()
old='    (eval "$1") > "$2" 2>&1 || status=$?'
assert s.count(old)==1
s=s.replace(old,'''    export tonic work python native
    case "$1" in
        *link-defaults.sh*) limit=630 ;;
        *driver-options.sh*) limit=360 ;;
        *driver-jobs.sh*) limit=180 ;;
        *) limit=300 ;;
    esac
    python3 -B "$GITHUB_WORKSPACE/crash-limit.py" "$fault ${2##*/} $1" "$limit" sh -ec "$1" > "$2" 2>&1 || status=$?
    grep -E '^(BEGIN|END) ' "$2" || :
    if [ -f "$RUNNER_TEMP/timed-out" ]; then cat "$2"; exit 124; fi''')
p.write_text(s)
