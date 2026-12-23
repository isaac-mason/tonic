#!/usr/bin/env bash
# Is the crash the numbering of locale facets? Prints num_put's number in both images, and numbers the library's copy in the usual order first.
set -uo pipefail
. "$(dirname "$0")/common.sh"
. "$wide/tools.sh"
target=$2
out=$W/results/facets
mkdir -p "$out" "$W/facets"
cd "$W/facets"
cat > put.cpp <<'X'
#include <cstdio>
#include <locale>
#include <ostream>
void number(const char *who) { std::printf("%s: num_put<char> is facet %ld\n", who, (long)std::num_put<char>::id.__get()); std::fflush(stdout); }
void put(std::ostream &stream) {
#ifdef CLASSIC
    std::locale::classic();
#endif
#ifdef NUMBERS
    number("library");
#endif
    stream << 42 << ' ' << 1.5;
}
X
cat > use.cpp <<'X'
#include <cstdio>
#include <locale>
#include <sstream>
void put(std::ostream &stream);
int main() {
    std::ostringstream stream;
#ifdef NUMBERS
    std::printf("program: num_put<char> is facet %ld\n", (long)std::num_put<char>::id.__get());
    std::fflush(stdout);
#endif
    put(stream);
    std::printf("[%s]\n", stream.str().c_str());
}
X
for compiler in tonic clang-private clang; do
    target_env "$target" "$compiler"
    for variant in "" "-DNUMBERS" "-DCLASSIC" "-DCLASSIC -DNUMBERS"; do
        rm -f libput.so use
        $CXX -O1 -shared -fPIC $variant put.cpp -o libput.so && $CXX -O1 $variant use.cpp ./libput.so -o use || { echo "$compiler '$variant': does not build"; continue; }
        LD_LIBRARY_PATH=$RUN_LIBRARIES ./use > text 2>&1
        echo "$compiler '$variant': exit $?"
        sed 's/^/    /' text
    done
done 2>&1 | tee "$out/facets.txt"
