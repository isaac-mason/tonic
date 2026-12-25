set -u
shard=$1
T=$PWD/out/tonic
w=$RUNNER_TEMP/first
mkdir -p "$w"
printf '#include <stdio.h>\nint main(void) { return puts("c") < 0; }\n' > "$w/a.c"
printf '#include <iostream>\nint main() { try { throw 1; } catch (int) { std::cout << "c++\\n"; } }\n' > "$w/b.cpp"
targets=$(sed -n '/^builtins_targets="/,/"$/p' update | tr -d '"' | sed 's/^builtins_targets=//')
bad=0 good=0 index=0
for target in $targets; do
    case $target in *-none | *-freestanding) continue ;; esac
    index=$((index + 1))
    [ $((index % 8)) = "$shard" ] || continue
    for kind in "cc a.c" "c++ b.cpp"; do
        set -- $kind
        if timeout 900 "$T" "$1" -target "$target" "$w/$2" -o "$w/out" > "$w/$target-$1.log" 2>&1; then
            good=$((good + 1)); rm -f "$w/$target-$1.log" "$w/out"
        else
            bad=$((bad + 1)); echo "FAILED $target $1: $(grep -m1 -E 'error|tonic:' "$w/$target-$1.log" | cut -c1-260)"
        fi
    done
done
echo "RESULT linked $good, failed $bad"
test "$bad" = 0
