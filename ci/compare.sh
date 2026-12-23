set -eu
mkdir -p build/compare
cd build/compare
echo '#include <stdio.h>
int main(void) {return puts("ready") < 0;}' > test.c
echo '#include <iostream>
int main() {std::cout << "ready\n";}' > test.cpp
for target in "$3" aarch64-macos x86_64-linux-musl x86_64-windows-gnu; do
    for compiler in cc c++; do
        source=test.c
        if [ "$compiler" = c++ ]; then source=test.cpp; fi
        "$2" "$compiler" -target "$target" "$source" -o result.exe
        mv result.exe earlier.exe
        "$1" "$compiler" -target "$target" "$source" -o result.exe
        cmp earlier.exe result.exe
        echo "$compiler $target byte-identical"
    done
done
