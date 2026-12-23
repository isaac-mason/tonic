set -eu
export LC_ALL=C
T=$PWD/build/stage1/out/tonic
target=$(uname -m)-linux-gnu
archive=$("$T" cc -target "$target" -print-file-name=libunwind.a)
stub=$("$T" cc -target "$target" -print-file-name=libgcc_s.so)
real=$(gcc -print-file-name=libgcc_s.so.1)
echo "$archive $stub $real"
readelf -W -s "$archive" | awk '$4=="FUNC" && ($5=="WEAK" || $5=="GLOBAL") && $7!="UND" { print $8 }' | sort -u > archive.txt
for p in stub real; do
    readelf -W --dyn-syms "${!p}" | awk '$4=="FUNC" && $7!="UND" {print $8}' | sort -u > "$p.txt"
    cut -d@ -f1 "$p.txt" | sort -u > "$p.names"
done
echo "INVENTORY"
cat archive.txt
echo "REAL"
grep -E 'frame|Unwind|personality' real.txt
echo "STUB"
cat stub.txt
comm -23 archive.txt stub.names > missing
while IFS= read -r symbol; do
    printf 'extern char ref[] __asm__("%s"); void *volatile ptr=ref; int main(void) {return ptr==0;}\n' "$symbol" > ref.c
    old=0; new=0
    "$T" cc -target "$target" -static-libgcc ref.c -o old >old.log 2>&1 || old=$?
    "$T" cc -target "$target" ref.c -o new >new.log 2>&1 || new=$?
    echo "DELTA $symbol $old $new $(grep -Fx "$symbol" real.names || true)"
done < missing
