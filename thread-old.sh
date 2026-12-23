set -eu
A=$(uname -m)
T=$PWD/build/stage1/out/tonic
out=$RUNNER_TEMP/old
tests/thread-exit.sh "$T" "$out" "$A-linux-gnu.2.17"
for name in c cpp plugin.so; do
    readelf -W -V "$out/$name"
    readelf -W --dyn-syms "$out/$name" | grep -E 'GCC_|GLIBC_' || true
    if nm --defined-only "$out/$name" | grep -E ' (_Unwind_|__unw_|unw_)'; then exit 1; fi
done
if find "$out" build/stage1/out -name 'libgcc_s.so*' | grep .; then exit 1; fi
image=quay.io/pypa/manylinux2014_$A
docker run --rm -v "$PWD/tests:/tests:ro" -v "$out:/sample" -w /sample "$image" sh -ec '
getconf GNU_LIBC_VERSION
rpm -q libgcc
readelf --dyn-syms -W /lib64/libgcc_s.so.1 | grep -E "(_Unwind_|__gcc_personality|__register_frame|__deregister_frame)"
gcc -DLOAD_PLUGIN /tests/programs/thread_host.c -pthread -ldl -o plugin
/tests/thread-exit-run.sh'
