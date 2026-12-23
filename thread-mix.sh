set -eu
T=$PWD/build/stage1/out/tonic
mkdir -p "$RUNNER_TEMP/mix"
cd "$RUNNER_TEMP/mix"
cat > plugin.cpp <<'END'
#include <stdexcept>
#include <pthread.h>
#include <unistd.h>
struct Guard { int *p; ~Guard() { ++*p; } };
extern "C" int raising() {
    int i=0;
    try { Guard g{&i}; throw std::runtime_error("test"); }
    catch (const std::runtime_error &) { return i; }
    return 0;
}
extern "C" void *leaving(void *p) {
    Guard g{(int *)p};
    pthread_exit(p);
}
extern "C" void *waiting(void *p) {
    Guard g{(int *)p};
    for (;;) { pthread_testcancel(); usleep(1000); }
}
END
cat > host.c <<'END'
#include <dlfcn.h>
#include <stdio.h>
#include <pthread.h>
#include <string.h>
#include <stdlib.h>
void *load(char *name, int flags) {
    void *p=dlopen(name,RTLD_NOW|flags);
    if(!p) { puts(dlerror()); exit(2); }
    return p;
}
int main(int argc, char **argv) {
    int flags=!strcmp(argv[1],"global") ? RTLD_GLOBAL : RTLD_LOCAL;
    load(argv[2],flags);
    load(argv[3],flags);
    void *p=load(argv[4],flags);
    if (!strcmp(argv[5],"raising")) {
        int (*f)()=dlsym(p,argv[5]);
        return f()!=1;
    }
    void *(*fn)(void *)=dlsym(p,argv[5]);
    pthread_t t;
    int count=0;
    void *answer;
    if(pthread_create(&t,NULL,fn,&count)) return 3;
    int cancel=!strcmp(argv[5],"waiting");
    if(cancel && pthread_cancel(t)) return 4;
    if(pthread_join(t,&answer)) return 5;
    return count!=1 || answer!=(cancel ? PTHREAD_CANCELED : (void *)&count);
}
END
gcc host.c -ldl -pthread -o host
g++ -fPIC -shared plugin.cpp -o system.so -pthread
"$T" c++ -target $(uname -m)-linux-gnu -fPIC -shared plugin.cpp '-Wl,-rpath,$ORIGIN' -o tonic.so
failed=0
for mode in global local; do
    for first in './tonic.so ./system.so' './system.so ./tonic.so' 'libgcc_s.so.1 ./tonic.so' './tonic.so libgcc_s.so.1'; do
        for plugin in ./tonic.so ./system.so; do
            for action in raising leaving waiting; do
                status=0
                timeout 10 env LD_DEBUG=bindings ./host "$mode" $first "$plugin" "$action" 2> trace || status=$?
                echo "mix $mode $first $plugin $action status=$status"
                if [ "$action" = raising ] || [ "$status" != 0 ]; then
                    grep -E 'binding file .* (to .*):.*(_Unwind_(RaiseException|Resume|ForcedUnwind)|__cxa_throw. |__gxx_personality_v0)' trace || true
                fi
                if [ "$status" != 0 ]; then failed=1; tail -4 trace; fi
            done
        done
    done
done
exit "$failed"
