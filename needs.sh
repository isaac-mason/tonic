set -eu
mkdir -p n && cd n
echo 'int main(void) { return 0; }' > plain.c; cp plain.c plain.cpp
echo 'int _Unwind_Backtrace(int (*)(void *, void *), void *); static int f(void *c, void *n) { (void)c; (void)n; return 0; } int main(void) { return _Unwind_Backtrace(f, 0) == 99; }' > uses.c
echo 'int main() { try { throw 1; } catch (int) { return 0; } }' > uses.cpp
bad=0
needed() { readelf -Wd "$1" | grep NEEDED | sed 's/.*\[//;s/\]//' | tr '\n' ' '; }
for source in plain.c uses.c plain.cpp uses.cpp; do
    case $source in *.cpp) mode=c++ driver=--driver-mode=g++ ;; *) mode=cc driver=--driver-mode=gcc ;; esac
    for extra in "" "-lgcc_s" "-lgcc_s -lgcc" "-lgcc" "-shared-libgcc" "-Wl,--as-needed -lgcc_s"; do
        rm -f c.out t.out s.out o.out
        "$CLANG" $driver $source -fuse-ld=lld --ld-path="$LLD" $extra -o c.out && ./c.out
        "$TONIC" $mode $source $extra -o t.out && ./t.out
        "$OLD" $mode $source $extra -o o.out
        if [ $mode = c++ ]; then
            # the same static C++ library in both
            "$CLANG" $driver $source -fuse-ld=lld --ld-path="$LLD" -no-pie -nostdlib++ $extra "$("$TONIC" c++ -print-file-name=libc++abi.a)" "$("$TONIC" c++ -print-file-name=libc++.a)" -o s.out && ./s.out
        else cp c.out s.out; fi
        same=$(needed s.out | sed 's/libm\.so\.6 //') tonic=$(needed t.out)
        if [ "$(echo $same | tr ' ' '\n' | sort)" != "$(echo $tonic | tr ' ' '\n' | sort)" ]; then state=DIFFERENT; bad=1; elif [ "$same" != "$tonic" ]; then state=ORDER; bad=1; else state=SAME; fi
        echo "NEEDS $source [$extra] $state clang: $(needed c.out)| clang, tonic's libc++: $(needed s.out)| tonic: $tonic| tonic before: $(needed o.out)"
    done
done
"$TONIC" c++ uses.cpp -Wl,-y,__tls_get_addr -o t.out 2>&1 | sed "s#.*/##;s/^/TLS /"
exit $bad
