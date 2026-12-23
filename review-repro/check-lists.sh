#!/bin/bash
# check-lists.sh: run in a checkout; changes three committed files, then asks ./update --check whether they are as generated
printf '\nint planted_glibc_header;\n' >> lib/libc/include/generic-glibc/stdio.h
printf '\nint planted_glibc_arch;\n' >> lib/libc/include/x86-linux-gnu/bits/fcntl.h
printf '\nint planted_exempt;\n' >> lib/libc/glibc/stdlib/atexit.c
printf '\nint planted_musl_header;\n' >> lib/libc/include/generic-musl/stdio.h
printf '\nint planted_musl_arch;\n' >> lib/libc/include/x86_64-linux-musl/bits/signal.h
printf '\n/* planted */\n' >> lib/libc/musl/libc.S
printf '\nint planted_control;\n' >> lib/libc/musl/src/string/strlen.c
git diff --stat
./update --check glibc; echo "glibc exit $?"; ./update --check musl; echo "musl exit $? (only strlen.c is named)"
