#!/bin/sh
# A generator can fail before touching any of the seeded files.
set -eu
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
source_root=$(cd "$(dirname "$0")/.." && pwd)
cp update pins "$work"
mkdir -p "$work/tools" "$work/bin" "$work/build/tools" "$work/build/upstream"
cp tools/fetch.sh tools/llvm_source.sh tools/stage-pieces.sh tools/update_glibc.cpp tools/update_mingw.cpp tools/process_headers.cpp tools/tool_support.h "$work/tools"
cd "$work"
. ./pins
# GNU tar also runs in Git Bash. On Linux a drive-qualified path can be
# reproduced inside the fixture without touching a Windows drive.
if [ "$(uname -s)" = Linux ]; then
    (
        . ./tools/fetch.sh
        TONIC_BUILD=D:/build
        sources=$TONIC_BUILD/upstream/sources
        mkdir -p "$sources" zlib-fixture
        echo header > zlib-fixture/zlib.h
        archive=$TONIC_BUILD/upstream/zlib-fixture.tar.gz
        tar -czf - zlib-fixture > "$archive"
        hash=$(sha256sum < "$archive")
        extract_archive zlib fixture "${hash%% *}"
        cmp zlib-fixture/zlib.h "$sources/zlib-fixture/zlib.h"
    )
fi
export PATH="$work/bin:$PATH" TONIC_BUILD="$work/build"
# Linux must run the generator even with matching output left by an older
# build. On the other hosts the committed names and bytes are the inputs.
(
    mkdir -p kernel/bin kernel/headers/any-linux-any/linux kernel/headers/x86-linux-any/asm
    export PATH="$work/kernel/bin:$PATH"
    printf '#!/bin/sh\necho "$system"\n' > kernel/bin/uname
    printf '#!/bin/sh\nexit 29\n' > kernel/bin/docker
    chmod +x kernel/bin/*
    cat > tools/linux_headers.sh <<'EOF'
set -eu
test "$system" = Linux
echo "$2 $3" >> kernel/generated
cp -R kernel/headers/. "$4/"
EOF
    header=any-linux-any/linux/version.h
    arch=x86-linux-any/asm/test.h
    echo shared > "kernel/headers/$header"
    echo specific > "kernel/headers/$arch"
    mkdir -p lib/libc/include
    export system=Linux
    ./update linux
    cp pins kernel/pins
    cp -R kernel/headers "build/upstream/linux-headers-$linux_commit"
    : > kernel/generated
    ./update --check linux
    grep -Fxq "$linux_version $linux_commit" kernel/generated

    reject_linux() {
        if ./update --check linux > log 2>&1 || grep -q '^ok:' log; then
            echo "$system accepted $1" >&2
            exit 1
        fi
    }
    echo stale > "kernel/headers/$header"
    reject_linux "changed generator output"
    grep -q '^differs: lib/libc/include/any-linux-any' log
    : > kernel/generated
    for system in Darwin MINGW64_NT-10.0; do
        ./update --check linux
        echo changed > "lib/libc/include/$header"
        reject_linux "changed header"
        echo shared > "lib/libc/include/$header"
        mv "lib/libc/include/$arch" "lib/libc/include/$arch.moved"
        reject_linux "renamed header"
        rm "lib/libc/include/$arch.moved"
        reject_linux "missing header"
        cp "kernel/headers/$arch" "lib/libc/include/$arch"
        touch "lib/libc/include/$arch.extra"
        reject_linux "extra header"
        rm "lib/libc/include/$arch.extra"
        for key in linux_version linux_commit linux_headers_sha256; do
            echo "$key=stale" >> pins
            reject_linux "stale $key"
            cp kernel/pins pins
        done
        ./update --check linux
    done
    test ! -s kernel/generated
)

pin_files() {
    for kind in files headers; do
        if failure=none ./update --check "$1" > log 2>&1; then return; fi
        actual=$(sed -n "s/^update: $1's $kind are \([0-9a-f]*\), pinned .*/\1/p" log)
        [ -z "$actual" ] || printf '%s_%s_sha256=%s\n' "$1" "$kind" "$actual" >> pins
    done
}
reject_files() {
    component=$1
    shift
    for file; do
        cp "lib/libc/$file" file.before
        echo planted >> "lib/libc/$file"
        if failure=none ./update --check "$component" > log 2>&1 || grep -q '^ok:' log; then
            echo "$component: a changed $file was accepted" >&2
            cat log >&2
            exit 1
        fi
        mv file.before "lib/libc/$file"
    done
}

# A source mirror is eligible only after a failed transfer with a known pin.
(
    . ./tools/fetch.sh
    echo upstream > release
    pin=$(archive_sha256 release)
    curl() {
        while [ "$1" != -o ]; do shift; done
        echo "$3" >> requests
        case "$3" in
            down) return 28 ;;
            corrupt) echo invalid > "$2" ;;
            good) cp release "$2" ;;
            *) exit 2 ;;
        esac
    }
    fetch_archive retry "$pin" down good
    cmp release "$archive"
    test "$(cat requests)" = "$(printf 'down\ngood')"
    for spec in 'corrupt good' 'down corrupt' 'down down'; do
        : > requests
        set -- $spec
        if fetch_archive broken "$pin" "$1" "$2" 2> log; then exit 1; fi
        test ! -f "$archive"
        if [ "$1" = corrupt ]; then test "$(cat requests)" = corrupt; fi
    done
    : > requests
    if fetch_archive unpinned '' down good; then exit 1; fi
    test "$(cat requests)" = down
)
mkdir -p lib/libc/glibc lib/libc/include/generic-glibc lib/libc/include/x86-linux-gnu/bits lib/libc/mingw
echo arch > lib/libc/include/x86-linux-gnu/bits/fcntl.h
echo shared > lib/libc/include/generic-glibc/stdio.h
touch "build/upstream/glibc-$glibc_commit.done" "build/upstream/mingw-w64-$mingw_commit.done"
cat > bin/cmake <<'EOF'
#!/bin/sh
if [ "$1" = --build ] && [ "$failure" = build ]; then
    echo "fixture build failed" >&2
    exit 17
fi
EOF
chmod +x bin/cmake

# Git Bash cannot extract a symlink before its target. This forward link
# in glibc's benchmark data must not be in the generator's source archive.
(
    git init -q upstream
    mkdir -p upstream/benchtests/strcoll-inputs upstream/include
    echo original > upstream/include/header.h
    echo input > upstream/benchtests/strcoll-inputs/filelist#en_US.UTF-8
    ln -s filelist#en_US.UTF-8 upstream/benchtests/strcoll-inputs/filelist#C
    git -C upstream add .
    git -C upstream -c user.name=Test -c user.email=test@example.org commit -qm fixture
    git -C upstream tag "glibc-$glibc_version"
    git config --file "$work/gitconfig" "url.$work/upstream.insteadOf" https://sourceware.org/git/glibc.git
    export GIT_CONFIG_GLOBAL="$work/gitconfig"
    commit=$(git -C upstream rev-parse HEAD)
    printf 'glibc_commit=%s\n' "$commit" >> pins
    cat > build/tools/update_glibc <<'EOF'
#!/bin/sh
set -eu
cmp upstream/include/header.h "$1/include/header.h"
test ! -e "$1/benchtests/strcoll-inputs/filelist#C"
EOF
    chmod +x build/tools/update_glibc
    pin_files glibc
    failure=none ./update --check glibc

    git -C upstream tag glibc-9.98
    git -C upstream tag glibc-9.99
    refuse_glibc() {
        cp pins pins.before
        if failure=none ./update glibc "$1" > log 2>&1 || ! grep -Fq "lib/libc/include/*-linux-gnu are glibc $2's headers" log || ! cmp pins.before pins; then
            echo "glibc: the headers of $2 were taken for those of $1" >&2
            cat log >&2
            exit 1
        fi
    }
    cp pins pins.glibc
    refuse_glibc 9.98 "$glibc_version"
    echo newer > lib/libc/include/x86-linux-gnu/bits/fcntl.h
    failure=none ./update glibc 9.98
    grep -Fxq glibc_version=9.98 pins
    failure=none ./update --check glibc
    refuse_glibc 9.99 9.98
    echo arch > lib/libc/include/x86-linux-gnu/bits/fcntl.h
    mv pins.glibc pins
    printf 'glibc_commit=%s\n' "$glibc_commit" >> pins
)

# Musl's header sets must be those of the pinned commit.
(
    c++ -std=c++17 tools/process_headers.cpp -o build/tools/process_headers
    targets="arm-linux-musl:arm aarch64-linux-musl:aarch64 loongarch64-linux-musl:loongarch64 m68k-linux-musl:m68k mips-linux-musl:mips mips64-linux-musl:mips64 mips64-linux-musln32:mipsn32 powerpc-linux-musl:powerpc powerpc64-linux-musl:powerpc64 riscv32-linux-musl:riscv32 riscv64-linux-musl:riscv64 s390x-linux-musl:s390x x86-linux-musl:i386 x86_64-linux-musl:x86_64 x86_64-linux-muslx32:x32"
    source=build/upstream/musl-$musl_commit
    mkdir -p "$source/arch" "$source/compat" "$source/include" "$source/src" "$source/crt" "$source/ldso" "$source/tools"
    : > "$source.done"
    printf 'fixture\n' > "$source/COPYRIGHT"
    printf '\n' > "$source/crt/crt1.c"
    printf '\n' > "$source/crt/rcrt1.c"
    printf '\n' > "$source/crt/Scrt1.c"
    printf '\n' > "$source/ldso/dlstart.c"
    : > "$source/tools/mkalltypes.sed"
    printf 'typedef int fixture_t;\n' > "$source/include/alltypes.h.in"
    for entry in $targets; do
        arch=${entry##*:}
        mkdir -p "$source/arch/$arch/bits"
        printf '#define __ARCH\n' > "$source/arch/$arch/bits/alltypes.h.in"
        printf '__NR_fixture 1\n' > "$source/arch/$arch/bits/syscall.h.in"
    done
    mkdir -p "$source/arch/generic/bits"
    echo shared > "$source/arch/generic/bits/fcntl.h"
    echo shared > "$source/include/stdio.h"
    echo arch > "$source/arch/x86_64/bits/signal.h"
    mkdir -p lib/libc/musl lib/libc/musl/crt lib/libc/musl/ldso
    cp -R "$source/arch" "$source/compat" "$source/include" "$source/src" lib/libc/musl/
    cp "$source/COPYRIGHT" lib/libc/musl/COPYRIGHT
    cp "$source/crt/crt1.c" "$source/crt/rcrt1.c" "$source/crt/Scrt1.c" lib/libc/musl/crt/
    cp "$source/ldso/dlstart.c" lib/libc/musl/ldso/
    mkdir -p lib/libc/musl/src/internal lib/libc/musl/src/fenv/loongarch64 lib/libc/musl/src/time/x32 lib/libc/musl/arch/hexagon lib/libc/musl/src/fenv/hexagon lib/libc/musl/src/setjmp/hexagon lib/libc/musl/src/signal/hexagon lib/libc/musl/src/thread/hexagon
    printf '\n' > lib/libc/musl/src/internal/version.h
    printf '\n' > lib/libc/musl/src/fenv/loongarch64/fenv-sf.c
    printf '\n' > lib/libc/musl/libc.S
    find lib/libc/musl \( -name '*.h.in' -o -name arch.mak \) -delete
    mkdir -p lib/libc/include/generic-musl/bits
    printf '#define __ARCH\ntypedef int fixture_t;' > lib/libc/include/generic-musl/bits/alltypes.h
    printf '__NR_fixture 1\nSYS_fixture 1' > lib/libc/include/generic-musl/bits/syscall.h
    mkdir -p lib/libc/include/x86_64-linux-musl/bits lib/libc/include/hexagon-linux-musl
    printf arch > lib/libc/include/x86_64-linux-musl/bits/signal.h
    printf shared > lib/libc/include/generic-musl/stdio.h
    printf shared > lib/libc/include/generic-musl/bits/fcntl.h
    printf kept > lib/libc/include/hexagon-linux-musl/stdio.h
    pin_files musl
    ./update --check musl > log
    grep -Fx "ok: musl" log
    reject_files musl include/x86_64-linux-musl/bits/signal.h include/generic-musl/stdio.h include/hexagon-linux-musl/stdio.h musl/libc.S
    for file in alltypes.h syscall.h; do
        cp "lib/libc/include/generic-musl/bits/$file" bits.before
        echo changed >> "lib/libc/include/generic-musl/bits/$file"
        if ./update --check musl > log 2>&1 || grep -q '^ok:' log ||
            ! grep -q "^Files .*generic-musl/bits/$file .* differ" log; then
            echo "musl: stale bits/$file was accepted" >&2
            cat log >&2
            exit 1
        fi
        mv bits.before "lib/libc/include/generic-musl/bits/$file"
    done
    ./update --check musl > log
    grep -Fx "ok: musl" log

    next=$(printf '%040d' 1)
    cp -R "$source" "build/upstream/musl-$next"
    : > "build/upstream/musl-$next.done"
    echo newer > "build/upstream/musl-$next/arch/x86_64/bits/signal.h"
    echo newer > "build/upstream/musl-$next/include/stdio.h"
    mkdir lib/libc/include/old-linux-musl
    ./update musl "$next"
    for file in x86_64-linux-musl/bits/signal.h=newer generic-musl/stdio.h=newer hexagon-linux-musl/stdio.h=kept; do
        [ "$(cat "lib/libc/include/${file%=*}")" = "${file#*=}" ] || { echo "musl: ${file%=*} is not the new commit's" >&2; exit 1; }
    done
    [ ! -e lib/libc/include/old-linux-musl ] || { echo "musl: a header set that is gone was kept" >&2; exit 1; }
    grep -Fxq "musl_commit=$next" pins
    ./update --check musl
)

failed=0
mkdir -p lib/libc/include/any-windows-any tools/pieces "build/upstream/mingw-w64-$mingw_commit/mingw-w64-headers"
cat > "build/upstream/mingw-w64-$mingw_commit/mingw-w64-headers/configure" <<'EOF'
#!/bin/sh
case $0 in
/*) echo "configure bakes in $0" >&2; exit 1 ;;
esac
EOF
echo crt/fixture.c > tools/pieces/mingw-x86_64-sources.txt
for component in glibc mingw; do
    echo original > "lib/libc/$component/header.h"
    echo header > lib/libc/include/any-windows-any/header.h
    cat > "build/tools/update_$component" <<'EOF'
#!/bin/sh
if [ "$failure" = generator ]; then
    echo "fixture generator failed" >&2
    exit 23
fi
if [ "${0##*/}" = update_mingw ]; then
    test -d "$3"
    mkdir -p "$1/tools/pieces"
    echo crt/fixture.c > "$1/tools/pieces/mingw-x86_64-sources.txt"
    echo header > "$1/lib/libc/include/any-windows-any/header.h"
fi
EOF
    chmod +x "build/tools/update_$component"
    if [ "$component" = glibc ]; then
        pin_files glibc
        reject_files glibc include/x86-linux-gnu/bits/fcntl.h include/generic-glibc/stdio.h glibc/header.h
    fi
    failure=none ./update --check "$component" > log
    grep -Fx "ok: $component" log
    for failure in generator build; do
        if failure="$failure" ./update --check "$component" > log 2>&1 ||
            grep -q "^ok:" log || ! grep -q "fixture $failure failed" log; then
            echo "$component: $failure failure was lost" >&2
            cat log >&2
            failed=1
        fi
    done
done
reject_mingw() {
    if failure=none ./update --check mingw > log 2>&1 || grep -q '^ok:' log || ! grep -Fq "$2" log; then
        echo "mingw: $1 was accepted" >&2
        cat log >&2
        failed=1
    fi
}
echo stale > lib/libc/include/any-windows-any/header.h
reject_mingw "a stale header" "differs: lib/libc/include/any-windows-any"
echo header > lib/libc/include/any-windows-any/header.h
echo crt/extra.c >> tools/pieces/mingw-x86_64-sources.txt
reject_mingw "a stale source list" "differs: tools/pieces/mingw-x86_64-sources.txt"
echo crt/fixture.c > tools/pieces/mingw-x86_64-sources.txt
echo crt/extra.c > tools/pieces/mingw-extra-sources.txt
reject_mingw "a source list nothing generates" "not generated: tools/pieces/mingw-extra-sources.txt"
rm tools/pieces/mingw-extra-sources.txt

(
    mkdir -p drive/bin drive/llvm/compiler-rt/lib/builtins drive/recorded
    cat > drive/bin/uname <<'EOF'
#!/bin/sh
echo MINGW64_NT-10.0
EOF
    cat > drive/bin/cygpath <<'EOF'
#!/bin/sh
echo "D:$2"
EOF
    cat > drive/bin/tonic <<'EOF'
#!/bin/sh
EOF
    cat > drive/bin/cmake <<'EOF'
#!/bin/sh
while [ "$#" -gt 0 ]; do
    case $1 in
    -S) source=${2#D:} ;;
    -B) build=${2#D:} ;;
    esac
    shift
done
cp "$build/../wrappers/"* "$recorded"
include=$(printf '%s' "D:$source" | tr / '\\')
cat > "$build/build.ninja" <<NINJA
build a.dir/absvdi2.c.o: C_COMPILER__a D\$:$source/absvdi2.c || order
  DEFINES = -DFIRST
  FLAGS = -O3
  INCLUDES = -I$include -I$include\\..\\..\\..\\third-party\\siphash\\include

build a.dir/helpers.dir/cas.S.o: ASM_COMPILER__a D\$:$build/helpers.dir/cas.S || order
  FLAGS = -O3

build helpers.dir/cas.S | \${cmake_ninja_workdir}helpers.dir/cas.S: CUSTOM_COMMAND D\$:$source/aarch64/lse.S
NINJA
EOF
    chmod +x drive/bin/*
    export PATH="$work/drive/bin:$PATH" recorded="$work/drive/recorded"
    sh "$source_root/tools/capture-builtins.sh" --tonic drive/bin/tonic --llvm-source drive/llvm \
        --target aarch64-linux-gnu --out drive/list
    cat > drive/expected <<'EOF'
absvdi2.c.o absvdi2.c -DFIRST -I@root@/llvm/compiler-rt/lib/builtins -O3
cas.S.o aarch64/lse.S -O3
EOF
    diff drive/expected drive/list
    for name in cc ar ranlib; do
        grep -Fq "\"D:$(cd -P drive/bin && pwd)/tonic\" $name %*" "drive/recorded/$name.cmd"
    done
)

(
    root=$work/captures
    mkdir -p "$root/tools" "$root/bin"
    printf '#!/bin/sh\necho 4\n' > "$root/bin/nproc"
    chmod +x "$root/bin/nproc"
    cat > "$root/tools/capture-builtins.sh" <<'EOF'
while [ "$#" -gt 0 ]; do
    case $1 in
    --target) target=$2 ;;
    --out) out=$2 ;;
    esac
    shift
done
tries=0
while [ "$target" = "$first" ] && [ ! -f "${out%/*}/builtins-$second.txt" ]; do
    tries=$((tries + 1))
    [ "$tries" -lt 300 ] || exit 1
    sleep 0.1
done
case " $broken " in *" $target "*) exit 1 ;; esac
echo "$target" > "$out"
EOF
    parts=$(sed -n -e '/^builtins_targets=/,/"$/p' -e '/^wait_for_captures() {/,/^}/p' -e '/^generate_builtins() {/,/^}/p' "$work/update")
    eval "$parts"
    fail() { echo "$*" >&2; exit 1; }
    set -- $builtins_targets
    export PATH="$root/bin:$PATH" TONIC_EXECUTABLE="$root/bin/nproc" first=$1 second=$2
    for broken in "" "$3 ${12}"; do
        export broken
        rm -rf "$root/lists"
        mkdir "$root/lists"
        status=0
        (generate_builtins "$root/lists" "$root") 2> "$root/log" || status=$?
        [ "$status" = "${broken:+1}" ] || [ "$status${broken:+failed}" = 0 ]
        [ -z "$broken" ] || grep -Fxq "capture-builtins failed for $broken" "$root/log"
        for target do
            case " $broken " in *" $target "*) continue ;; esac
            [ "$(cat "$root/lists/builtins-$target.txt")" = "$target" ]
        done
    done
)

# On macOS mktemp uses TMPDIR only when the template names it.
mkdir temporary recorded
cat > recorded/mktemp <<EOF
#!/bin/sh
for template; do :; done
case \$template in
"$work/temporary"/*) exec "$(command -v mktemp)" "\$@" ;;
esac
echo "mktemp: \$* is outside TMPDIR" >&2
exit 1
EOF
chmod +x recorded/mktemp
for failure in none generator; do
    status=0
    failure=$failure PATH="$work/recorded:$PATH" TMPDIR="$work/temporary" ./update mingw > log 2>&1 || status=$?
    if { [ "$failure" = none ] && [ "$status" != 0 ]; } || { [ "$failure" != none ] && [ "$status" = 0 ]; } ||
        [ -n "$(ls -A temporary)" ] || grep -q 'is outside TMPDIR' log; then
        echo "mingw: $failure exited with status $status and left $(ls -A temporary)" >&2
        cat log >&2
        failed=1
    fi
done

# The committed files stay whole when any upstream input is missing.
mkdir -p windows/tree windows/repository/lib/libc/mingw/include windows/repository/lib/libc/mingw/crt \
    windows/repository/lib/libc/include/any-windows-any windows/repository/tools/pieces windows/configured
c++ -std=c++17 tools/update_mingw.cpp -o windows/update_mingw
(
    cd windows
    crt=tree/mingw-w64-crt
    threads=tree/mingw-w64-libraries/winpthreads
    mkdir -p "$crt/crt" "$crt/lib-common" "$threads/src" "$threads/include" tree/mingw-w64-headers/include
    mkdir tree/COPYING.MinGW-w64-runtime
    for file in COPYING DISCLAIMER DISCLAIMER.PD COPYING.MinGW-w64-runtime/COPYING.MinGW-w64-runtime.txt; do
        echo "license $file" > "tree/$file"
    done
    echo 'int crt;' | tee "$crt/crt/crtexe.c" "$crt/crt/crtdll.c" "$crt/crt/main.c" > "$threads/src/thread.c"
    : > "$crt/config.h.in"
    for directory in lib64 libarm64; do
        for archive in mingw32 mingwex mingwthrd ucrt_extra kernel32; do
            echo "${directory}_lib${archive}_a_SOURCES = crt/main.c"
        done
    done > "$crt/Makefile.am"
    echo EXPORTS > "$crt/lib-common/first.def"
    printf 'CREATE libmerged.a\nADDLIB libfirst.a\nSAVE\nEND\n' > "$crt/lib-common/merged.mri"
    echo EXPORTS > "$crt/lib-common/first_onecore.def"
    echo EXPORTS > "$crt/lib-common/first_windowsapp.def"
    printf 'CREATE libonecore.a\nADDLIB libfirst_onecore.a\nSAVE\nEND\n' > "$crt/lib-common/onecore.mri"
    printf 'CREATE libwindowsapp.a\nADDLIB libfirst_windowsapp.a\nSAVE\nEND\n' > "$crt/lib-common/windowsapp.mri"
    printf 'include_HEADERS = include/pthread.h\nlibwinpthread_la_SOURCES = src/thread.c\n' > "$threads/Makefile.am"
    echo threads > "$threads/include/pthread.h"
    printf 'baseheaddir = /include\nbasehead_HEADERS = include/windows.h\n' > configured/Makefile
    echo windows > tree/mingw-w64-headers/include/windows.h
    echo committed | tee repository/lib/libc/mingw/crt/old.c repository/lib/libc/mingw/COPYING \
        repository/lib/libc/include/any-windows-any/old.h > repository/tools/pieces/mingw-x86_64-sources.txt
    : > repository/lib/libc/mingw/include/config.h
    cp -R repository committed
    status=0
    for missing in mingw-w64-headers/include/windows.h COPYING DISCLAIMER DISCLAIMER.PD \
        COPYING.MinGW-w64-runtime/COPYING.MinGW-w64-runtime.txt mingw-w64-crt/crt/main.c \
        mingw-w64-libraries/winpthreads/src/thread.c mingw-w64-crt/lib-common/first.def; do
        mv "tree/$missing" missing
        if ./update_mingw repository tree configured > log 2>&1; then
            echo "mingw: a source tree without $missing was accepted" >&2
            status=1
        fi
        if ! diff -r committed repository >&2; then
            echo "mingw: a source tree without $missing changed the committed files" >&2
            status=1
        fi
        mv missing "tree/$missing"
        rm -r repository
        cp -R committed repository
    done
    ./update_mingw repository tree configured || status=1
    if [ -e repository/lib/libc/mingw/crt/old.c ] || [ -e repository/lib/libc/include/any-windows-any/old.h ] ||
        ! cmp tree/mingw-w64-crt/crt/main.c repository/lib/libc/mingw/crt/main.c ||
        ! grep -Fxq 'merged first' repository/lib/libc/mingw/merged-import-libs.txt ||
        ! grep -Fxq 'onecore first_onecore' repository/lib/libc/mingw/merged-import-libs.txt ||
        ! grep -Fxq 'windowsapp first_windowsapp' repository/lib/libc/mingw/merged-import-libs.txt; then
        echo "mingw: a complete source tree was not installed" >&2
        status=1
    fi
    for file in COPYING DISCLAIMER DISCLAIMER.PD COPYING.MinGW-w64-runtime/COPYING.MinGW-w64-runtime.txt; do
        cmp "tree/$file" "repository/lib/libc/mingw/${file##*/}" || status=1
    done
    exit "$status"
) || failed=1

(
    mkdir -p downloads/bin
    cat > downloads/bin/curl <<'EOF'
#!/bin/sh
while [ "$1" != -o ]; do shift; done
case $3 in *"$lost"*) exit 22 ;; esac
echo "$3" > "$2"
EOF
    chmod +x downloads/bin/curl
    export PATH="$work/downloads/bin:$PATH"
    cp pins downloads/pins
    status=0
    for case in "https sqlite 9990000 2031" "amalgamation sqlite 9990000 2031" "https box2d 9.9.9" "https macos 99.9 https://example.org/sdk.pkg" "none macos 99.9 https://example.org/sdk.pkg"; do
        # shellcheck disable=SC2086
        set -- $case
        export lost=$1
        shift
        if ./update "$@" > log 2>&1 || ! cmp pins downloads/pins; then
            echo "$*: an update that lost $lost changed the pins or passed" >&2
            cat log >&2
            status=1
        fi
        cp downloads/pins pins
    done
    lost=none ./update sqlite 9990000 2031
    (
        . ./pins
        [ "$sqlite_version $sqlite_amalgamation_version $sqlite_year" = "9990000 9990000 2031" ]
        [ "$sqlite_sha256" = "$(echo https://sqlite.org/2031/sqlite-src-9990000.zip | sha256sum | cut -d' ' -f1)" ]
        [ "$sqlite_amalgamation_sha256" = "$(echo https://sqlite.org/2031/sqlite-amalgamation-9990000.zip | sha256sum | cut -d' ' -f1)" ]
    ) || { echo "sqlite: the new pins are wrong" >&2; status=1; }
    cp downloads/pins pins
    exit "$status"
) || failed=1

mkdir full
cat > full/write_file.cpp <<'EOF'
#include "tool_support.h"
int main(int, char **argv) {
    tool::write_file(argv[1], std::string(1 << 16, 'x'));
    if (argv[2]) tool::write_output(std::string(1 << 16, 'x'));
}
EOF
c++ -std=c++17 -I"$source_root/tools" full/write_file.cpp -o full/write_file
cc -c -I"$source_root/tools/vendor/xz" "$source_root/tools/vendor/puff/puff.c" -o full/puff.o
cc -c -I"$source_root/tools/vendor/xz" "$source_root/tools/vendor/xz/standalone.c" -o full/xz.o
c++ -std=c++17 -I"$source_root/tools/vendor/xz" "$source_root/tools/extract_pkg.cpp" full/puff.o full/xz.o -o full/extract_pkg
python3 -B - full/fixture.pkg <<'EOF'
import lzma, struct, sys, zlib
def entry(name, data):
    path = name.encode() + b"\0"
    return b"070707" + b"0" * 12 + b"%06o" % 0o100644 + b"0" * 35 + b"%06o%011o" % (len(path), len(data)) + path + data
chunk = lzma.compress(entry("sdk/file.h", b"x" * 65536) + entry("TRAILER!!!", b""), check=lzma.CHECK_CRC32)
payload = b"pbzx" + struct.pack(">QQQ", 1 << 24, 0, len(chunk)) + chunk
table = b"<xar><file><name>Payload</name><offset>0</offset><length>%d</length></file></xar>" % len(payload)
packed = zlib.compress(table)
with open(sys.argv[1], "wb") as package:
    package.write(b"xar!" + struct.pack(">HHQQI", 28, 1, len(packed), len(table), 0) + packed + payload)
EOF
full/extract_pkg full/fixture.pkg full/out sdk
[ "$(wc -c < full/out/file.h)" -eq 65536 ]
rejects_full_disk() {
    label=$1
    shift
    if (trap '' XFSZ; ulimit -f 8; "$@") > full/stdout 2> log || ! grep -q "unable to write" log; then
        echo "$label: a full disk was lost" >&2
        cat log >&2
        failed=1
    fi
}
rejects_full_disk write_file full/write_file full/written
full/write_file full/written
rejects_full_disk write_output full/write_file /dev/null output
rejects_full_disk extract_pkg full/extract_pkg full/fixture.pkg full/cut sdk

mkdir -p installed/aarch64/usr/local/musl/include
echo 'int kept;' > installed/aarch64/usr/local/musl/include/kept.h
c++ -std=c++17 "$source_root/tools/process_headers.cpp" -o full/process_headers
full/process_headers --abi musl --search-path installed --out headers 2> log
[ "$(cat headers/aarch64-linux-musl/kept.h)" = 'int kept;' ]
ln -s missing.h installed/aarch64/usr/local/musl/include/lost.h
if full/process_headers --abi musl --search-path installed --out headers 2> log || ! grep -q "unable to read" log; then
    echo "process_headers: a header that cannot be read was skipped" >&2
    cat log >&2
    failed=1
fi

# A source that exists but cannot be copied must not preserve a stale header.
c++ -std=c++17 tools/update_glibc.cpp -o build/tools/update_glibc
mkdir -p source/header.h lib/libc/glibc/include
if build/tools/update_glibc source . > log 2>&1 || ! grep -q "unable to copy" log; then
    echo "glibc: copy failure was lost" >&2
    cat log >&2
    failed=1
fi
rm -r source/header.h
echo header > source/header.h
mkdir -p source/sysdeps/x86_64/x32
touch source/sysdeps/x86_64/x86-lp_size.h source/sysdeps/x86_64/x32/x86-lp_size.h
for licence in COPYING.LIB LICENSES; do echo "license $licence" > "source/$licence"; done
for licence in COPYING.LIB LICENSES; do
    rm -f lib/libc/glibc/COPYING.LIB lib/libc/glibc/LICENSES
    if ! build/tools/update_glibc source . > log 2>&1 || ! cmp source/COPYING.LIB lib/libc/glibc/COPYING.LIB ||
        ! cmp source/LICENSES lib/libc/glibc/LICENSES; then
        echo "glibc: the licences were not copied" >&2
        cat log >&2
        failed=1
    fi
    mv "source/$licence" licence
    if build/tools/update_glibc source . > log 2>&1; then
        echo "glibc: a source tree without $licence was accepted" >&2
        failed=1
    fi
    mv licence "source/$licence"
done

# The headers carry the texts that their SPDX tags name, and no others.
(
    mkdir -p kernel-source/LICENSES/preferred kernel-source/LICENSES/exceptions
    cd kernel-source
    echo copying > COPYING
    printf 'Valid-License-Identifier: GPL-2.0\nValid-License-Identifier: GPL-2.0+\ngpl\n' > LICENSES/preferred/GPL-2.0
    printf 'Valid-License-Identifier: MIT\nmit\n' > LICENSES/preferred/MIT
    printf 'Valid-License-Identifier: X11\nx11\n' > LICENSES/preferred/X11
    printf 'SPDX-Exception-Identifier: Linux-syscall-note\nnote\n' > LICENSES/exceptions/Linux-syscall-note
    printf 'headers_install:\n\tmkdir -p $(INSTALL_HDR_PATH)/include/linux\n\tcp *.h $(INSTALL_HDR_PATH)/include/linux\n' > Makefile
    echo '/* SPDX-License-Identifier: ((GPL-2.0+ WITH Linux-syscall-note) OR MIT) */' > dual.h
    echo '// SPDX-License-Identifier: GPL-2.0' > single.h
    git init -q
    commit() {
        git add .
        git -c user.name=Test -c user.email=test@example.org commit -qm fixture
        git tag "$1"
    }
    commit known
    echo '/* SPDX-License-Identifier: Unknown-1.0 */' > unknown.h
    commit unknown
    cd ..
    for tag in known unknown; do
        mkdir "kernel-$tag"
        status=0
        sh "$source_root/tools/linux_headers.sh" "file://$work/kernel-source" "$tag" \
            "$(git -C kernel-source rev-parse "$tag^{commit}")" "$work/kernel-$tag" > "kernel-$tag.log" 2>&1 || status=$?
        case $tag in
        known) [ "$status" = 0 ] ;;
        unknown) [ "$status" != 0 ] && grep -q 'no text for Unknown-1.0' kernel-unknown.log && [ -z "$(ls -A kernel-unknown)" ] ;;
        esac || { echo "linux: headers with $tag licences exited with status $status" >&2; cat "kernel-$tag.log" >&2; exit 1; }
    done
    rm kernel-source/LICENSES/preferred/X11
    diff -r kernel-source/LICENSES kernel-known/any-linux-any/LICENSES &&
        cmp kernel-source/COPYING kernel-known/any-linux-any/COPYING
) || failed=1

# The Linux reference archive keeps llvm-dlltool and llvm-lib as links to llvm-ar,
# and tools.sh also invokes llvm-objcopy, so the extraction must carry every target.
(
    mkdir -p tests/bar
    cp "$source_root/tests/bar/clang.sh" tests/bar/clang.sh
    cp "$source_root/tests/host.sh" tests/host.sh
    version=${llvm_tag#llvmorg-}
    prefix=LLVM-$version-Linux-X64
    mkdir -p "clang-archive/$prefix/bin"
    bin="clang-archive/$prefix/bin"
    printf '#!/bin/sh\necho "clang version %s"\n' "$version" > "$bin/clang-${version%%.*}"
    chmod +x "$bin/clang-${version%%.*}"
    ln -s "clang-${version%%.*}" "$bin/clang"
    printf '#!/bin/sh\nexit 0\n' > "$bin/llvm-ar"
    chmod +x "$bin/llvm-ar"
    ln -s llvm-ar "$bin/llvm-dlltool"
    ln -s llvm-ar "$bin/llvm-lib"
    printf '#!/bin/sh\nexit 0\n' > "$bin/llvm-objcopy"
    chmod +x "$bin/llvm-objcopy"
    ln -s llvm-objcopy "$bin/objcopy"
    ln -s llvm-objcopy "$bin/llvm-strip"
    tar -cf "$work/llvm.tar" -C clang-archive "$prefix"
    cat > bin/gh <<'EOF'
#!/bin/sh
archive=$CLANG_FIXTURE_ARCHIVE
if command -v sha256sum >/dev/null 2>&1; then
    digest=$(sha256sum < "$archive" | cut -d' ' -f1)
else
    digest=$(shasum -a 256 < "$archive" | cut -d' ' -f1)
fi
case "$1 $2" in
    "release view") printf 'sha256:%s\n' "$digest" ;;
    "release download")
        while [ "$#" -gt 0 ]; do
            if [ "$1" = --pattern ]; then name=$2; shift; fi
            shift
        done
        cp "$archive" "$name" ;;
    *) exit 2 ;;
esac
EOF
    cat > bin/zstd <<'EOF'
#!/bin/sh
cat "$CLANG_FIXTURE_ARCHIVE"
EOF
    chmod +x bin/gh bin/zstd
    mkdir -p clang-out
    if ! CLANG_FIXTURE_ARCHIVE="$work/llvm.tar" tests/bar/clang.sh x86_64-linux 0 clang-out > clang.log 2>&1 ||
        ! test -x "clang-out/$prefix/bin/llvm-objcopy" ||
        ! grep -Fq "clang version $version" clang-out/version.txt; then
        echo "clang: Linux reference extraction lost a tool or link target" >&2
        cat clang.log >&2
        exit 1
    fi
)
exit "$failed"
