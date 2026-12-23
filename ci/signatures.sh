set -eux
t=$1
mkdir -p build/sign
cd build/sign
echo '#include <stdio.h>
int main(void) {return puts("signed") < 0;}' > main.c
echo 'int meaning(void) { return 42; }' > lib.c
"$t" cc main.c -Wl,-headerpad_max_install_names -Wl,-rpath,@loader_path/one -o original
"$t" cc -dynamiclib lib.c -Wl,-install_name,@rpath/original.dylib -o original.dylib
verify() {
    codesign --verify --strict --verbose=2 "$1"
    codesign -dv "$1"
}
verify original
verify original.dylib
./original
cp original stripped
"$t" strip stripped
verify stripped
./stripped
cp original renamed
"$t" install_name_tool -rpath @loader_path/one @loader_path/two renamed
verify renamed
otool -l renamed | grep -F '@loader_path/two'
./renamed
cp original.dylib changed.dylib
"$t" install_name_tool -id @rpath/changed.dylib changed.dylib
verify changed.dylib
"$t" strip -x changed.dylib
verify changed.dylib
cp original apple
/usr/bin/strip -u -r apple
verify apple
./apple
for f in ../demo-*/out/bin/count_SHARED ../demo-*/out/lib/libtally_SHARED.dylib; do
    verify "$f"
    otool -L "$f"
    otool -l "$f" | grep -F '@loader_path/../lib'
done
for f in ../demo-*/out/bin/count_SHARED; do
    if [ "$(uname -m)" = arm64 ] || file "$f" | grep -q x86_64; then "$f"; fi
done
