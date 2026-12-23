set -eu
T=$PWD/build/stage1/out/tonic
arch=$(uname -m)
mkdir -p probe
cd probe
ulimit -c 0
cat > worker.c <<'END'
#include <pthread.h>
#include <unistd.h>
struct Args { int cancel, count; };
#ifdef __cplusplus
struct Cleanup {
    struct Args *args;
    ~Cleanup() { ++args->count; write(2,"cleanup\n",8); }
};
extern "C"
#else
static void clean(struct Args **args) { ++(*args)->count; write(2,"cleanup\n",8); }
#endif
void *worker(void *data) {
    struct Args *args = (struct Args *)data;
#ifdef __cplusplus
    Cleanup guard{args};
#else
    struct Args *guard __attribute__((cleanup(clean))) = args;
#endif
    if (!args->cancel) pthread_exit(data);
    for (;;) pthread_testcancel();
}
#ifndef PLUGIN
#include "main.h"
#endif
END
cp worker.c worker.cpp
cat > main.h <<'END'
#include <stdio.h>
#include <dlfcn.h>
int main(int argc, char **argv) {
    struct Args args = {argv[1][0] == 'c', 0};
#ifdef HOST
    void *dll = dlopen(argv[2], RTLD_NOW | RTLD_LOCAL);
    if (!dll) { puts(dlerror()); return 3; }
    void *(*worker)(void *) = (void *(*)(void *))dlsym(dll, "worker");
    if (!worker) return 4;
#endif
    pthread_t thread;
    void *result;
    if (pthread_create(&thread, 0, worker, &args)) return 5;
    if (args.cancel && pthread_cancel(thread)) return 6;
    if (pthread_join(thread, &result)) return 7;
    printf("joined count=%d\n", args.count);
    if (result != (args.cancel ? PTHREAD_CANCELED : (void *)&args)) return 8;
    return args.count == 1 ? 0 : 9;
}
END
cat > host.c <<'END'
#define HOST
#include <pthread.h>
struct Args { int cancel, count; };
#include "main.h"
END
cat > tiny.cpp <<'END'
#include <pthread.h>
#include <stdio.h>
struct X { ~X() { puts("cleanup"); } };
int main() { X x; pthread_exit(nullptr); }
END
gcc host.c -g -pthread -ldl -o host
gcc --version
clang-18 --version
getconf GNU_LIBC_VERSION
run() {
    local name=$1 file=$2
    shift 2
    stat -c '%n %s bytes' "$file"
    readelf -d "$file" | grep NEEDED || true
    readelf -Ws "$file" | grep -E ' (_Unwind_Resume|__gxx_personality_v0|__gcc_personality_v0)(@|$)' || true
    for action in exit cancel; do
        if [[ $name == *plugin ]]; then cmd=(./host "$action" "./$file"); else cmd=("./$file" "$action"); fi
        status=0
        timeout 10 "${cmd[@]}" > "$name-$action.log" 2>&1 || status=$?
        echo "RESULT $name $action $status $(tr '\n' ' ' < "$name-$action.log")"
        if [[ $name == tonic-* && $status -gt 127 ]]; then
            timeout 30 gdb -q -nx -batch -ex 'set debuginfod enabled off' -ex 'set pagination off' -ex 'handle SIG32 nostop noprint pass' -ex run -ex 'bt 30' -ex 'info sharedlibrary' -ex 'x/i $pc' --args "${cmd[@]}" > "$name-$action-bt.log" 2>&1 || true
            cat "$name-$action-bt.log"
        fi
    done
}
build() {
    local name=$1 kind=$2 file=$1-$2 src=worker.cpp
    shift 2
    local flags=() libs=()
    case $kind in
    c) src=worker.c; flags+=(-fexceptions) ;;
    plugin) flags+=(-fPIC -shared -DPLUGIN) ;;
    esac
    if [[ $name == llvm ]]; then
        flags+=(-rtlib=compiler-rt -unwindlib=none -Wl,--exclude-libs,ALL)
        if [[ $kind != c ]]; then
            flags+=(-stdlib=libc++ -nostdlib++)
            libs+=(/usr/lib/llvm-18/lib/libc++.a /usr/lib/llvm-18/lib/libc++abi.a)
        fi
        libs+=(/usr/lib/llvm-18/lib/libunwind.a)
    fi
    if "$@" -O1 -g -pthread "${flags[@]}" "$src" "${libs[@]}" -o "$file" > "$file-build.log" 2>&1; then
        run "$file" "$file"
    else
        echo "BUILD FAILED $file"; tail -20 "$file-build.log"
    fi
}
for kind in cpp c plugin; do
    cc=cc; cxx=c++; g=g++; clang=clang++-18
    if [[ $kind == c ]]; then cxx=cc; g=gcc; clang=clang-18; fi
    build tonic "$kind" "$T" "$cxx" -target "$arch-linux-gnu"
    build gcc "$kind" "$g"
    build clang "$kind" "$clang"
    build clang-static "$kind" "$clang" -rtlib=compiler-rt -unwindlib=libunwind -static-libgcc
    build llvm "$kind" "$clang"
done
"$T" c++ -target "$arch-linux-gnu" tiny.cpp -o tiny
status=0
timeout 10 ./tiny || status=$?
echo "TINY $status"
if curl --retry 2 -fsSL https://ziglang.org/download/index.json -o index.json; then
    key=$arch-linux
    version=$(jq -r --arg key "$key" '[keys[] | select(test("^[0-9]+\\.[0-9]+\\.[0-9]+$"))] | .[]' index.json | sort -V | tail -1)
    url=$(jq -r --arg key "$key" --arg v "$version" '.[$v][$key].tarball' index.json)
    sha=$(jq -r --arg key "$key" --arg v "$version" '.[$v][$key].shasum' index.json)
    echo "Zig $version $url"
    if curl --retry 2 -fsSL "$url" -o zig.tar.xz && echo "$sha  zig.tar.xz" | sha256sum -c -; then
        mkdir zig
        tar -xf zig.tar.xz -C zig --strip-components=1
        ./zig/zig version
        for kind in cpp c plugin; do
            cxx=c++; if [[ $kind == c ]]; then cxx=cc; fi
            build zig "$kind" ./zig/zig "$cxx" -target "$arch-linux-gnu"
        done
    fi
fi
