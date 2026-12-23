set -eu
work=$RUNNER_TEMP/same; mkdir -p "$work"
cat > "$work/a.c" <<'E'
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
int main(int c, char **v) { printf("%f %s\n", sin(c), getenv("PATH")); return 0; }
E
cat > "$work/b.cpp" <<'E'
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <thread>
int main() { std::map<std::string, int> m{{"a", 1}}; std::thread t([&] { m["b"] = 2; }); t.join(); try { m[m.at("c") ? "d" : "e"]; } catch (std::exception &e) { std::cout << e.what() << m.size(); } }
E
echo 'int answer(void) { return 42; }' > "$work/w.c"
targets="x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu.2.28 x86_64-windows-gnu aarch64-windows-gnu x86_64-macos aarch64-macos"
make() {
    export TONIC_GLOBAL_CACHE_DIR=$work/cache; rm -rf "$TONIC_GLOBAL_CACHE_DIR"
    mkdir -p "$work/$1"; cd "$work"
    for t in $targets; do for o in "-O2" "-g"; do
        "$2" cc -target $t $o a.c -o out.bin -lm; mv out.bin "$1/$t-c$o"
        "$2" c++ -target $t $o b.cpp -o out.bin; mv out.bin "$1/$t-cxx$o"
    done; done
    for t in wasm32-freestanding wasm64-freestanding; do "$2" cc -target $t -c w.c -o out.bin; mv out.bin "$1/$t"; done
    cd - > /dev/null
}
make new "$PWD/$1"
git fetch -q --depth 1 origin refs/heads/work
rm -rf src cmake; git archive FETCH_HEAD src cmake CMakeLists.txt | tar -xf -
find src -type f -exec touch {} +
TONIC_KEEP_BUILD=1 ./bootstrap > "$RUNNER_TEMP/old.log" 2>&1 || { tail -30 "$RUNNER_TEMP/old.log"; exit 1; }
grep -q 'namedSdk' src/driver.cpp && { echo "the old source has the change"; exit 1; }
make old "$PWD/$1"
diff -r "$work/new" "$work/old" && echo "same: $(ls "$work/new" | wc -l) files"
