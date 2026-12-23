set -eu
A=$(uname -m)
T=$PWD/build/stage1/out/tonic
mkdir -p flags
sed -n '/^cat > worker.c/,/^gcc host.c/{ /^gcc host.c/!p; }' thread-exit.sh > flags/files
sed -n '/^run() {/,/^for kind in cpp/{ /^for kind in cpp/!p; }' thread-exit.sh > flags/functions
cd flags
ulimit -c 0
. ./files
. ./functions
gcc host.c -g -pthread -ldl -o host
for flag in -static-libgcc -unwindlib=libunwind -shared-libgcc -lgcc_eh -lgcc_s -unwindlib=libgcc; do
    for kind in cpp c plugin; do
        cxx=c++; if [[ $kind == c ]]; then cxx=cc; fi
        build "flag$flag" "$kind" "$T" "$cxx" -target "$A-linux-gnu" "$flag"
    done
done
for flag in '' -static -static-pie -static-libgcc -shared-libgcc -unwindlib=none -unwindlib=libgcc -unwindlib=libunwind -unwindlib=platform -nostdlib -nodefaultlibs -rtlib=compiler-rt; do
    for mode in cc c++; do
        echo "FLAGS $mode $flag"
        "$T" "$mode" -target "$A-linux-gnu" -### $flag tiny.cpp -o tiny 2>&1 | tail -2
    done
done
if [[ $A == x86_64 ]]; then
    for lang in cpp c; do
        cxx=c++; if [[ $lang == c ]]; then cxx=cc; fi
        build floor "$lang" "$T" "$cxx" -target "$A-linux-gnu.2.2.5"
    done
    for base in https://vault.centos.org/3.9/os/x86_64/{RedHat,CentOS}/RPMS/ https://archive.debian.org/debian/pool/main/g/gcc-3.4/; do
        if curl -fsSL "$base" -o index; then
            name=$(grep -oE '(libgcc-[0-9][^"]*\.x86_64\.rpm|libgcc1_[^"]*_amd64.deb)"' index | cut -d'"' -f1 | head -1)
            if [[ -n $name ]]; then
                echo "OLD $base$name"
                curl -fsSL "$base$name" -o package
                if [[ $name == *.deb ]]; then dpkg-deb -x package old; else rpm2cpio package | cpio -id './lib64/libgcc_s*'; fi
                find . -type f -name 'libgcc_s*' -exec readelf --dyn-syms -W {} \; | grep -E '(_Unwind_|__gcc_personality|__register_frame|__deregister_frame)' || true
                break
            fi
        fi
    done
fi
