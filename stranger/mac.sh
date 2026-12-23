#!/bin/bash
# usage: mac.sh <package folder> <output folder>
set -u
s=$(cd "$(dirname "$0")" && pwd); dl=$(cd "$1" && pwd); mkdir -p "$2"; o=$(cd "$2" && pwd)
export OUT=$o; . "$s/lib.sh"
arch=$(uname -m); [ "$arch" = arm64 ] && arch=aarch64
archive=$(ls "$dl"/*.tar.xz); name=$(basename "$archive" .tar.xz)
root=$RUNNER_TEMP/stranger; mkdir -p "$root"; cd "$root"; cp "$s"/src/* .
system=/usr/bin:/bin:/usr/sbin:/sbin
section "system"
t "version" 0 "sw_vers; uname -m; spctl --status; id -un"
t "checksum" 0 "cd '$dl' && shasum -a 256 -c *.sha256"
mkdir tools; for n in cmake ctest ninja; do p=$(command -v $n) && ln -s "$p" tools/$n; done

section "quarantine"
quarantine="0081;$(printf %x "$(date +%s)");Safari;$(uuidgen)"
t "turn Gatekeeper on" any "sudo spctl --master-enable; sudo spctl --global-enable; spctl --status"
mkdir marked byhand; cp "$archive" marked/; cp "$archive" byhand/
xattr -w com.apple.quarantine "$quarantine" "marked/$name.tar.xz"; xattr -w com.apple.quarantine "$quarantine" "byhand/$name.tar.xz"
t "tar in Terminal, then run" any "cd byhand && tar xf $name.tar.xz && xattr $name/tonic; $name/tonic --version"
cat > limited.sh <<'L'
seconds=$1; shift; "$@" & p=$!; ( sleep "$seconds"; kill -9 $p ) 2>/dev/null & w=$!; wait $p; c=$?; kill $w 2>/dev/null; exit $c
L
t "Archive Utility" any "sh limited.sh 90 open -W -g -a 'Archive Utility' 'marked/$name.tar.xz'; for i in 1 2 3 4 5 6 7 8 9 10 11 12; do [ -d marked/$name/lib/libc ] && break; sleep 5; done; ls marked; xattr -l marked/$name/tonic"
[ -d "marked/$name" ] || { cp -R "byhand/$name" "marked/$name"; }
xattr -p com.apple.quarantine "marked/$name/tonic" > /dev/null 2>&1 || xattr -r -w com.apple.quarantine "$quarantine" "marked/$name"
t "quarantined tonic, run" any "sh limited.sh 30 marked/$name/tonic --version"
t "quarantined tonic, assessment" any "spctl --assess -vv --type execute marked/$name/tonic; codesign -dv marked/$name/tonic"
t "quarantined tonic, after xattr -d" any "xattr -dr com.apple.quarantine marked/$name; sh limited.sh 30 marked/$name/tonic --version"

tree=$root/byhand/$name
section "Apple's tools present: what CMake takes"
export TONIC_GLOBAL_CACHE_DIR=$root/cache
check_strip() {
    label=$1; path=$2; toolchain=$3
    rm -rf "p-$label"; cp -R "$s/proj" "p-$label"
    # the ordinary project keeps CMake's own rpath rules, so the build folder is what must change
    sed -i '' '/^if(NOT WIN32)/,/^endif()/d' "p-$label/CMakeLists.txt"
    t "$label: configure and build" 0 "cd p-$label && PATH=$path cmake -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE='$toolchain' && PATH=$path cmake --build build"
    t "$label: CMakeCache" any "grep -E '^CMAKE_(STRIP|INSTALL_NAME_TOOL|AR|RANLIB|NM|OTOOL|OBJCOPY|LINKER|OSX_SYSROOT|OSX_ARCHITECTURES)[:-]' p-$label/build/CMakeCache.txt; grep -rn 'INSTALL_NAME_TOOL\|CMAKE_STRIP' p-$label/build/CMakeFiles/*/CMake*Compiler.cmake"
    t "$label: the install script's commands" any "grep -n -B1 -A4 'execute_process\|_STRIP' p-$label/build/cmake_install.cmake"
    t "$label: install --strip, traced" any "cd p-$label && PATH=$path cmake --install build --prefix \$PWD/inst --strip -v; echo \"install exit \$?\"; PATH=$path cmake -DCMAKE_INSTALL_PREFIX=\$PWD/traced -DCMAKE_INSTALL_DO_STRIP=1 --trace-expand --trace-format=human -P build/cmake_install.cmake 2>&1 | grep execute_process"
    t "$label: run the installed program" any "p-$label/inst/bin/demo"
    t "$label: run it with the build folder gone" any "mv p-$label/build p-$label/moved; p-$label/inst/bin/demo; c=\$?; mv p-$label/moved p-$label/build; exit \$c"
}
inspect() {
    label=$1
    for side in build/demo inst/bin/demo; do
        t "$label: $side symbols" any "$nm -a p-$label/$side | wc -l; $nm p-$label/$side | head -12; ls -l p-$label/$side; codesign -v p-$label/$side && echo signature valid"
        t "$label: $side LC_RPATH" any "$otool -l p-$label/$side | grep -A2 LC_RPATH"
    done
}
xcode=$(xcode-select -p); nm=$root/apple/nm; otool=$root/apple/otool; mkdir apple
cp "$(xcrun -f llvm-nm)" "$nm"; cp "$(xcrun -f llvm-otool)" "$otool" 2>/dev/null; cp "$(xcrun -f llvm-objdump)" apple/llvm-objdump
t "the inspecting tools work alone" 0 "$nm --version | head -2; $otool --version | head -2; $otool -l $tree/tonic | head -3"
t "Xcode in place" 0 "xcode-select -p; xcrun -f strip install_name_tool; ls -d /Applications/Xcode*.app /Library/Developer/CommandLineTools"
check_strip withxcode "$root/tools:$system" "$tree/cmake/tonic.cmake"
inspect withxcode

section "hide Xcode, the command line tools and Homebrew's compilers"
vault=/private/var/vault; sudo mkdir "$vault"
for p in /Applications/Xcode*.app /Library/Developer/CommandLineTools /Library/Developer/PrivateFrameworks "$HOME/Library/Developer"; do
    [ -e "$p" ] || [ -L "$p" ] && sudo mv "$p" "$vault/$(echo "$p" | tr / _)"
done
for p in $(ls -d /opt/homebrew/Cellar/{llvm*,gcc*,binutils*} /usr/local/Cellar/{llvm*,gcc*,binutils*} 2>/dev/null); do sudo mv "$p" "$vault/$(echo "$p" | tr / _)"; done
sudo rm -f /var/db/xcode_select_link /private/var/select/developer_dir; sudo chmod 700 "$vault"; sudo chown root "$vault"
unset DEVELOPER_DIR SDKROOT; for v in $(env | sed -n 's/^\(XCODE[^=]*\)=.*/\1/p'); do unset "$v"; done
t "xcode-select finds nothing" fail "PATH=$system xcode-select -p"
t "xcrun finds nothing" fail "PATH=$system sh limited.sh 20 xcrun -f strip"
t "Apple's cc is only a stand-in" fail "PATH=$system sh limited.sh 20 /usr/bin/cc --version"
t "strip and install_name_tool are only stand-ins" any "ls -l /usr/bin/strip /usr/bin/install_name_tool; sh limited.sh 20 /usr/bin/strip byhand/x; echo exit \$?; sh limited.sh 20 /usr/bin/install_name_tool; echo exit \$?"
t "nothing under the usual places" any "ls /Applications | grep -i xcode; ls /Library/Developer; ls $vault; mdfind 'kMDItemCFBundleIdentifier == com.apple.dt.Xcode' | head"

check_strip noxcode "$root/tools:$system" "$tree/cmake/tonic.cmake"; inspect noxcode
mkdir bare; for d in /usr/bin /bin /usr/sbin /sbin; do for f in $d/*; do case ${f##*/} in strip|install_name_tool|llvm-*|nm|objdump|otool|ar|ranlib|ld|cc|c++|gcc|g++|clang*|lipo|xcrun|xcode-select) ;; *) ln -s "$f" bare/ 2>/dev/null ;; esac; done; done
t "a PATH without even the stand-ins" any "PATH=$root/tools:$root/bare; command -v strip install_name_tool cc; true"
check_strip bare "$root/tools:$root/bare" "$tree/cmake/tonic.cmake"; inspect bare
mkdir newer; cp -R "$tree/." newer/; cp "$s/../cmake/tonic.cmake" newer/cmake/
check_strip mainfile "$root/tools:$system" "$root/newer/cmake/tonic.cmake"; inspect mainfile

section "README without Xcode and without a network"
block="sandbox-exec -p '(version 1)(allow default)(deny network*)'"
t "the network is blocked" fail "$block curl -sS -m 10 https://github.com"
export PATH=$tree:$system
nonet() { t "$1" "$2" "$block sh -c '$3'" "${4:-}"; }
nonet "README line 1" 0 "tonic cc -target aarch64-macos hello.c -o hello"
nonet "README line 2" 0 "tonic c++ -target x86_64-windows-gnu app.cpp -o app.exe"
nonet "README clang-scan-deps line" 0 "tonic clang-scan-deps -format=p1689 -- tonic c++ -target aarch64-macos -std=c++20 -c app.cpp -o app.o"
nonet "native C" 0 "tonic cc hello.c -o native && ./native" "hello from C"
nonet "native C++" 0 "tonic c++ app.cpp -o nativexx && ./nativexx" "hello from C++"
section "every target"
for target in x86_64-linux-musl aarch64-linux-musl x86_64-linux-gnu aarch64-linux-gnu x86_64-macos aarch64-macos x86_64-windows-gnu aarch64-windows-gnu; do
    case $target in *windows*) x=.exe ;; *) x= ;; esac; d=$o/out/$target; mkdir -p "$d"
    nonet "$target C" 0 "tonic cc -target $target hello.c -o $d/hello$x"
    nonet "$target C++" 0 "tonic c++ -target $target app.cpp -o $d/app$x"
done
for bits in 32 64; do mkdir -p "$o/out/wasm$bits-freestanding"; nonet "wasm$bits" 0 "tonic cc -target wasm$bits-freestanding -nostdlib -Wl,--no-entry -Wl,--export=add add.c -o $o/out/wasm$bits-freestanding/add.wasm"; done
t "run what this Mac can run" any "for p in $o/out/$arch-macos/*; do \$p; done"
mkdir -p from; for f in "$s"/../from/*/; do [ -d "$f/out/$arch-macos" ] && { chmod -R +x "$f"; for p in "$f"out/$arch-macos/* "$f"out/cmake/$arch-macos/bin/demo; do t "from $(basename "$f"): ${p##*/}" 0 "'$p'"; done; }; done

section "places and another user"
odd="/opt/my tools é 空"; sudo mkdir -p "$odd"; sudo cp -R "$tree" "$odd/"; sudo chown -R root "$odd"; sudo chmod -R go-w "$odd"
sudo sysadminctl -addUser visitor -password "$(uuidgen)" > /dev/null 2>&1; sudo mkdir -p /tmp/visitor; sudo cp hello.c app.cpp /tmp/visitor; sudo chown -R visitor /tmp/visitor; sudo chmod 755 /tmp/visitor
sudo ln -s "$odd/$name/tonic" /tmp/visitor/tonic
v="cd /tmp/visitor && sudo -u visitor env -i HOME=/tmp/visitor PATH=$system"
t "read-only folder with spaces, as visitor" 0 "$v sh -c 'touch \"$odd/$name/x\" || \"$odd/$name/tonic\" c++ app.cpp -o a && ./a'" "hello from C++"
t "through a link, as visitor" 0 "$v sh -c './tonic c++ app.cpp -o b && ./b'" "hello from C++"
t "unwritable cache" fail "$v TONIC_GLOBAL_CACHE_DIR=/var/root/c ./tonic cc hello.c -o c"
t "two with an empty cache" 0 "export TONIC_GLOBAL_CACHE_DIR=$root/r; tonic c++ app.cpp -o r1 & a=\$!; tonic c++ app.cpp -o r2 & b=\$!; wait \$a && wait \$b && cmp r1 r2 && ./r1"
t "default minimum version of a program" any "$otool -l nativexx | grep -A3 LC_BUILD_VERSION; $otool -l $tree/tonic | grep -A3 LC_BUILD_VERSION"
for bad in nonsense aarch64-macos.x x86_64-ios; do t "target $bad" fail "tonic cc -target $bad hello.c -o x" "$bad"; done
t "missing file" fail "tonic cc nothere.c -o x" "nothere.c"; t "bad flag" fail "tonic cc --no-such-flag hello.c -o x"
hdiutil create -quiet -size 12m -fs HFS+ -volname small small.dmg; mkdir disk; hdiutil attach -quiet -nobrowse -mountpoint disk small.dmg
t "disk full: cache" fail "TONIC_GLOBAL_CACHE_DIR=$root/disk/c tonic c++ app.cpp -o x" "No space left"
hdiutil detach -quiet -force disk
cat "$table"
