#!/usr/bin/env bash
# Why does cmd/cgo/internal/testshared fail with tonic and pass with clang?
set -uo pipefail
. "$(dirname "$0")/common.sh"
. "$wide/tools.sh"
out=$W/results/goshared
mkdir -p "$out"
cat > "$W/bin/record" <<'EOF'
#!/bin/sh
echo "$@" >> "$RECORD"
exec "$REAL" "$@"
EOF
chmod +x "$W/bin/record"
export GOTOOLCHAIN=local CGO_ENABLED=1 GOROOT=$W/go
for compiler in $3; do
    target_env "$2" "$compiler"
    export GOCACHE=$W/cache-$compiler RECORD=$out/$compiler-commands.txt REAL=$tools/cc CC=$W/bin/record CXX=$tools/c++
    (cd "$W/go/src/cmd/cgo/internal/testshared" && "$W/go/bin/go" test -c -o "$W/shared-$compiler.test" . &&
        "$W/shared-$compiler.test" -test.v -testwork -testx -test.run 'TestGCData|TestTestInstalledShared|TestTrivialExecutable$' > "$out/$compiler.log" 2>&1)
    grep -E '^(---|\s+x\[)' "$out/$compiler.log"
    lib=$(find /tmp -path '*testshared*' -name 'lib*gcdata*p.so' -newer "$out/$compiler-commands.txt" 2> /dev/null | head -1)
    [ -n "$lib" ] || lib=$(find /tmp -name '*gcdata-p.so' 2> /dev/null | head -1)
    echo "library $lib"
    [ -n "$lib" ] && { readelf -SW "$lib"; readelf -dW "$lib"; readelf -p .comment "$lib"; readelf -rW "$lib" | head -40; } > "$out/$compiler-library.txt" 2>&1
    [ -n "$lib" ] && cp "$lib" "$out/$compiler-p.so"
    printf 'int x; int *y=&x; int f(void){return *y;}\n' > "$W/t.c"
    "$tools/cc" -shared -fPIC "$W/t.c" -o "$W/t.so" -v > "$out/$compiler-link.txt" 2>&1
    rm -rf /tmp/shared_test*
done
true
