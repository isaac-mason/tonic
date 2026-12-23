set -eu
mkdir -p n && cd n
echo 'int main(void) { return 0; }' > plain.c; cp plain.c plain.cpp
printf '#include <unwind.h>\nstatic _Unwind_Reason_Code f(struct _Unwind_Context *c, void *n) { (void)c; ++*(int *)n; return _URC_NO_REASON; }\nint main(void) { int n = 0; _Unwind_Backtrace(f, &n); return n < 1; }\n' > uses.c
echo 'int main() { try { throw 1; } catch (int) { return 0; } }' > uses.cpp
bad=0
needed() { readelf -Wd "$1" | grep NEEDED | sed 's/.*\[//;s/\]//' | tr '\n' ' '; }
for source in plain.c uses.c plain.cpp uses.cpp; do
    case $source in *.cpp) mode=c++ driver=--driver-mode=g++ ;; *) mode=cc driver=--driver-mode=gcc ;; esac
    for extra in "" "-lgcc_s" "-lgcc_s -lgcc" "-lgcc" "-shared-libgcc" "-Wl,--as-needed -lgcc_s"; do
        "$CLANG" $driver $source -fuse-ld=lld --ld-path="$LLD" $extra -o c.out && ./c.out
        "$TONIC" $mode $source $extra -o t.out && ./t.out
        # tonic's libc++ is private and static, and its libm is linked only when used
        clang=$(needed c.out) tonic=$(needed t.out) shared=$(needed c.out | sed 's/libstdc++\.so\.6 //;s/libm\.so\.6 //')
        if [ "$shared" = "$tonic" ]; then state=SAME; else state=DIFFERENT; bad=1; fi
        echo "NEEDS $source [$extra] $state clang: $clang| tonic: $tonic"
    done
done
exit $bad
