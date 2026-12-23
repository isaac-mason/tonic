#!/bin/sh
set -eu

here=$(cd "$(dirname "$0")" && pwd)
tonic=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
. "$here/host.sh"
work=$(mktemp -d)
work=$(cd "$work" && pwd)
trap 'rm -rf "$work"' EXIT
cd "$work"

cat > catch.cpp <<'EOF'
void call();
int run() {
    try {
        call();
    } catch (int value) {
        return value;
    }
    return 1;
}
EOF
echo 'int run(); int main() { return run(); }' > main.cpp
cat > call.cpp <<'EOF'
void thrower();
void call() {
    volatile char frame[64];
    frame[0] = 1;
    thrower();
    frame[1] = 2;
}
EOF
echo 'void thrower() { throw 7; }' > thrower.cpp
echo 'int data = 1;' > data.cpp
echo 'int data = 1;' > data.c
cat > aligned.s <<'EOF'
.text
.p2align 4
empty:
EOF
cat > zero.s <<'EOF'
.text
.globl _zero
.p2align 4
_zero:
.cfi_startproc
.cfi_def_cfa_offset 4096
.cfi_endproc
EOF
for section in __text __zlast; do
    cat > "frame$section.s" <<EOF
.section __TEXT,$section,regular,pure_instructions
.globl _frame
.p2align 2
_frame:
.cfi_startproc
.cfi_def_cfa w29,16
.cfi_offset w30,-8
.cfi_offset w29,-16
.cfi_endproc
.subsections_via_symbols
EOF
    cat > "call$section.s" <<EOF
.section __TEXT,$section,regular,pure_instructions
.globl __Z4callv
.p2align 2
__Z4callv:
.cfi_startproc
sub sp,sp,#48
str x30,[sp,#16]
.cfi_def_cfa_offset 48
.cfi_offset w30,-32
bl __Z7throwerv
ldr x30,[sp,#16]
add sp,sp,#48
ret
.cfi_endproc
.subsections_via_symbols
EOF
done
cat > entry-aarch64.s <<'EOF'
.text
.globl __Z4callv
.p2align 2
__Z4callv:
.cfi_startproc
sub sp,sp,#48
str x30,[sp,#16]
.cfi_def_cfa_offset 48
.cfi_offset w30,-32
.globl _inside
.alt_entry _inside
_inside:
bl __Z7throwerv
ldr x30,[sp,#16]
add sp,sp,#48
ret
.cfi_endproc
.subsections_via_symbols
EOF
cat > entry-x86_64.s <<'EOF'
.text
.globl __Z4callv
.p2align 4
__Z4callv:
.cfi_startproc
pushq %rbp
.cfi_def_cfa_offset 16
.cfi_offset %rbp, -16
movq %rsp, %rbp
.cfi_def_cfa_register %rbp
.globl _inside
.alt_entry _inside
_inside:
callq __Z7throwerv
popq %rbp
retq
.cfi_endproc
.subsections_via_symbols
EOF
echo 'extern int data; int *use = &data;' > use.cpp

failed=0
check() {
    name=$1
    program=$2
    status=0
    run_target "$target" "$work" "$work/$program" > "$program.out" 2>&1 || status=$?
    case $status in
    7) echo "$target $name passed" ;;
    77) echo "$target $name built" ;;
    *)
        echo "$target $name failed($status)"
        cat "$program.out"
        failed=1
        ;;
    esac
}

for target in aarch64-macos x86_64-macos; do
    for flags in -O0 -O2 "-O2 -flto" "-O2 -flto=thin"; do
        built=$(printf '%s' "$target$flags" | tr -d ' =')
        mkdir "$built"
        for source in main.cpp catch.cpp call.cpp thrower.cpp data.cpp use.cpp; do
            "$tonic" c++ -target "$target" $flags -c "$source" -o "$built/${source%.cpp}.o"
        done
        "$tonic" cc -target "$target" $flags -c data.c -o "$built/data-c.o"
        "$tonic" cc -target "$target" -c aligned.s -o "$built/aligned.o"
        "$tonic" cc -target "$target" -c zero.s -o "$built/zero.o"
        "$tonic" ar rcs "$built/libdata.a" "$built/data.o"
        (
            cd "$built"
            "$tonic" c++ -target "$target" $flags data.o main.o catch.o call.o thrower.o -o first
            "$tonic" c++ -target "$target" $flags main.o catch.o data.o call.o thrower.o -o middle
            "$tonic" c++ -target "$target" $flags main.o catch.o data-c.o call.o thrower.o -o c-object
            "$tonic" c++ -target "$target" $flags main.o catch.o call.o thrower.o data.o -o last
            "$tonic" c++ -target "$target" $flags main.o catch.o use.o libdata.a call.o thrower.o -o archive
            "$tonic" c++ -target "$target" $flags main.o catch.o aligned.o call.o thrower.o -o aligned
            "$tonic" c++ -target "$target" $flags main.o catch.o thrower.o zero.o call.o -o zero
            "$tonic" c++ -target "$target" $flags -dynamiclib data.o catch.o call.o thrower.o \
                -install_name @loader_path/libcall.dylib -o libcall.dylib
            "$tonic" c++ -target "$target" $flags main.o libcall.dylib -o shared
        )
        for name in first middle c-object last archive aligned zero shared; do
            check "$flags $name" "$built/$name"
        done
    done
done
for target in aarch64-macos x86_64-macos; do
    for order in "call.s thrower.cpp" "thrower.cpp call.s"; do
        cp "entry-${target%-macos}.s" call.s
        "$tonic" c++ -target "$target" main.cpp catch.cpp $order -o "entry-$target"
        check "alt-entry" "entry-$target"
    done
done
target=aarch64-macos
for section in __text __zlast; do
    "$tonic" c++ -target "$target" main.cpp catch.cpp "frame$section.s" "call$section.s" thrower.cpp -o "dwarf$section"
    check "$section" "dwarf$section"
done
exit $failed
