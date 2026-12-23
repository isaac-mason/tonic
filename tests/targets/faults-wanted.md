# Faults to put back

Intended rows of `tests/faults/table.txt`. The patches need the finished `src/`. Each test command begins
`python3 -B tests/targets.py "$tonic" --work "$work/targets" --skip compare,symbols` and goes on as shown.

| fault | host | the test goes on | the line that must fail | the patch |
|---|---|---|---|---|
| targets-be8 | any | `--filter armeb-linux-musl` | `armeb-linux-musl: failed: libpart.so: e_flags` | no `--be8` for big-endian ARM |
| targets-byte-order | any | `--filter aarch64be-linux-musl` | `aarch64be-linux-musl: failed: libpart.so: ELF class 64 little` | the triple of `aarch64be` is `aarch64` |
| targets-stub-pointer-size | any | `--filter arm-linux-gnu` | `arm-linux-gnu: failed:` | glibc stubs write `.quad` and `.balign 8` for 32-bit CPUs |
| targets-stub-byte-order | any | `--filter s390x-linux-gnu` | `s390x-linux-gnu: failed:` | the abilist is read for a little-endian target name |
| targets-arm-float | any | `--filter arm-linux-gnusf` | `arm-linux-gnusf: failed: libpart.so: e_flags` | `gnusf` gets `-mfloat-abi=hard` |
| targets-riscv-abi | any | `--filter riscv64-linux-muslf32` | `riscv64-linux-muslf32: failed: libpart.so: e_flags` | no `-mabi=lp64f` |
| targets-loongarch-abi | any | `--filter loongarch64-linux-muslsf` | `loongarch64-linux-muslsf: failed: libpart.so: e_flags` | no `-mabi=lp64s` |
| targets-mips-nan | any | `--filter mipsn8-linux-musl` | `mipsn8-linux-musl: failed: libpart.so: e_flags` | legacy NaN for the `n8` CPUs |
| targets-mipsf32-cpu | any | `--filter mipsf32-linux-musl` | `mipsf32-linux-musl: failed: libpart.so: e_flags` | baseline `mips32r2` instead of `mips1` |
| targets-mips-n32 | any | `--filter mips64-linux-musln32` | `mips64-linux-musln32: failed: libpart.so: ELF class 64` | no `-mabi=n32` |
| targets-long-double | any | `--filter powerpc64le-linux-gnu` | `powerpc64le-linux-gnu: failed:` | no `-mabi=ieeelongdouble` |
| targets-dynamic-linker | any | `--filter mips64el-linux-gnun32` | `mips64el-linux-gnun32: failed: program: the dynamic linker is` | n32 takes the n64 loader |
| targets-glibc-guard | any | `--filter riscv32-linux-gnu` | `riscv32-linux-gnu: failed:` | the default glibc version is not raised to the CPU's oldest |
| targets-header-guard | any | `--filter x86-linux-gnu` | `x86-linux-gnu: failed:` | a 32-bit x86 version guard of the glibc headers reads `__x86_64__` |
| targets-musl-time32 | any | `--filter arm-linux-musl` | `arm-linux-musl: failed:` | no `compat/time32` sources |
| targets-netbsd-note | any | `--filter arm-netbsd` | `arm-netbsd: failed: program: no NetBSD note of type 5` | no `ELF_NOTE_MARCH_DESC` |
| targets-bsd-version | any | `--filter x86_64-freebsd` | `x86_64-freebsd: failed: program: the FreeBSD note says` | `__FreeBSD_version` of another release |

## Rule 4: musl is plain upstream

Upstream lacks Zig's edits for these, so there is nothing to put back. The programs check what two of them were for.

- powerpc64, `nop` after `bl _start_c`: the static and dynamic programs of `powerpc64-linux-musl` link and run.
- s390x, `r14` zeroed at `_start`: `program.cpp` walks the stack to `_URC_END_OF_STACK` on `s390x-linux-musl`.
- x32, `__SI_CLOCK_PAD`: not covered. It moves `si_utime` and `si_stime`, and nothing runs x32.
