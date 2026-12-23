#!/bin/bash
# linux.sh <tonic>: small checks that need Linux
T=$1; here=$(cd "$(dirname "$0")" && pwd); W=$(mktemp -d); cd $W; export TONIC_GLOBAL_CACHE_DIR=$W/cache
printf 'STRINGTABLE\nBEGIN\n 1 "hello"\nEND\n' > s.rc
echo "== rc to a full device"; "$T" rc /fo /dev/full s.rc; echo "exit $? (0 is wrong)"
"$T" rc /fo /dev/stdout s.rc > /dev/full; echo "stdout redirected to a full device: exit $?"
echo 'int x;' > x.c; "$T" cc -target x86_64-linux-musl -E x.c > /dev/full; echo "cc -E to a full device: exit $?"
echo "== library names and the file system's case"
printf 'int WSAGetLastError(void); int mainCRTStartup(void){return WSAGetLastError();}\n' > w.c
for l in ws2_32 Ws2_32 WS2_32; do "$T" cc -target x86_64-windows-gnu -nostdlib w.c -l$l -o w.exe 2>&1 | head -2; echo "-l$l exit ${PIPESTATUS[0]}"; done
echo "== #pragma comment(lib)"
printf '#pragma comment(lib, "m")\ndouble cos(double); int main(int c,char**v){return (int)cos(c)*0;}\n' > p.c
"$T" cc -target x86_64-linux-gnu -fno-builtin p.c -o p; echo "tonic exit $?"
clang --version | head -1; clang -fuse-ld=lld -fno-builtin p.c -o p; echo "clang exit $?"
echo "== cache on FAT"
truncate -s 600M fat.img; mkfs.vfat fat.img > /dev/null; mkdir fat; sudo mount -o loop,uid=$(id -u) fat.img fat
echo 'int main(void){return 0;}' > m.c
for i in 1 2 3; do TONIC_CACHE_TRACE=1 TONIC_GLOBAL_CACHE_DIR=$W/fat/c "$T" cc -target x86_64-windows-gnu -nostdlib w.c -lws2_32 -o w.exe 2>&1 | cut -c33-140; done; sudo umount fat
echo "== writers that ignore a full disk"
g++ -std=c++20 -I$here/tools $here/tools/update_linux_headers.cpp -o ulh && mkdir -p sp/arm64/include && python3 -c "print('x'*300000)" > sp/arm64/include/a.h
truncate -s 1M small.img; mkfs.ext4 -q small.img; mkdir small; sudo mount -o loop small.img small; sudo chown $(id -u) small; dd if=/dev/zero of=small/fill bs=1k 2>/dev/null; truncate -s -40k small/fill
./ulh --search-path sp --out small/out > /dev/null 2>&1; echo "update_linux_headers on a full disk: exit $?, wrote $(find small/out -type f -exec stat -c %s {} + 2>/dev/null) of 300000"; sudo umount small
echo "== package when tar fails"
mkdir -p in/lib; echo x > in/tonic; chmod +x in/tonic; echo x > in/clang-scan-deps; echo z > in/lib/zlast; echo x > in/lib/$(printf 'n%.0s' $(seq 1 180))
TONIC_BUILD=$W/pb sh $here/package aarch64-linux 0.0.1 $W/in; echo "package exit $?"; tar tf pb/package/*.xz | tail -3 | cut -c1-80
