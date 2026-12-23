set -eu
top=$PWD work=$RUNNER_TEMP/same; mkdir -p "$work" "$RUNNER_TEMP/changed"
sed -n '/^cat > /,/^echo .int answer/p' sdk-same.sh > "$work/sources.sh"; . "$work/sources.sh"
targets="x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu x86_64-linux-gnu.2.17 aarch64-linux-gnu.2.28 x86_64-windows-gnu aarch64-windows-gnu x86_64-macos aarch64-macos"
make() {
    mkdir -p "$work/$1/build" "$work/$1/out"; cd "$work/$1/build"; export TONIC_GLOBAL_CACHE_DIR=$work/$1/cache
    cp "$work"/a.c "$work"/b.cpp "$work"/w.c .
    for t in $targets; do for o in -O2 -g; do
        "$2" cc -target $t $o a.c -o out.bin -lm; mv out.bin "../out/$t-c$o"
        "$2" c++ -target $t $o b.cpp -o out.bin; mv out.bin "../out/$t-cxx$o"
    done; done
    for t in wasm32-freestanding wasm64-freestanding; do "$2" cc -target $t -c w.c -o out.bin; mv out.bin "../out/$t"; done
    cd "$top"
}
cp -a build/stage1/out "$work/new-tonic"
make new "$work/new-tonic/tonic"
git fetch -q --depth 1 origin "${2:-main}"
git ls-files -z | xargs -0 rm -f
git archive FETCH_HEAD | tar -xf -
git ls-tree -r --name-only -z FETCH_HEAD | xargs -0 touch -h
rm -rf build/stage1/out
./bootstrap > "$RUNNER_TEMP/old.log" 2>&1 || { tail -30 "$RUNNER_TEMP/old.log"; exit 1; }
cp -a build/stage1/out "$work/old-tonic"
make old "$work/old-tonic/tonic"
for f in "$work"/new/out/*; do
    n=${f##*/} o=$work/old/out/${f##*/}
    if cmp -s "$f" "$o"; then echo "same: $n"; continue; fi
    echo "changed: $n $(stat -c %s "$o") -> $(stat -c %s "$f")"
    cp "$f" "$RUNNER_TEMP/changed/$n.new"; cp "$o" "$RUNNER_TEMP/changed/$n.old"
    case $n in *linux*) for s in old new; do (readelf -SW "$RUNNER_TEMP/changed/$n.$s" | sed -E 's/^ *\[ *[0-9]+\] *//' | awk '{print $1, $5}'; nm -S "$RUNNER_TEMP/changed/$n.$s" | cut -d' ' -f2-) | sort > "$work/$s.list"; done; diff "$work/old.list" "$work/new.list" | head -25 ;; esac
done
