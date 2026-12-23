set -eu
export TONIC_JOBS=$(nproc 2>/dev/null || sysctl -n hw.ncpu)
work=$PWD/build/faults
bad=0
tests/faults/run.sh "$@" "$work" strip install-name-tool || bad=1
for log in "$work"/logs/* "$work"/clean/*; do
    if [ -s "$log" ]; then echo "$log"; tail -25 "$log"; fi
done
exit "$bad"
