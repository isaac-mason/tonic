#!/bin/sh
set -eu
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir "$work/in" "$work/out"
printf 'training data\n' > "$work/in/clang.profdata"
hash=$(cmake -E sha256sum "$work/in/clang.profdata")
hash=${hash%% *}
revision=$(printf '%040d' 1)
source=$(printf '%040d' 2)

load_profile() {
    tools/profile.sh "$work" "$target" "$revision" "$work/out"
}

reject() {
    if load_profile >"$work/log" 2>&1; then
        echo "accepted invalid profile for $target ($1)" >&2
        exit 1
    fi
    test ! -e "$work/out/clang.profdata"
}

for target in aarch64-macos x86_64-linux-musl x86_64-windows-gnu; do
    case $target in
        *-windows-gnu) workload=tools/clang/lib/Sema/CMakeFiles/obj.clangSema.dir/Sema.cpp.obj ;;
        *) workload=clang/utils/perf-training ;;
    esac
    metadata=$work/$target.txt
    (cd "$work/in" && cmake -E tar cJf "$work/$target.tar.xz" -- clang.profdata)
    cat > "$work/valid" <<EOF
target $target
llvm $revision
source $source
seed $hash
instrumented $hash
workload $workload
sha256 $hash
EOF
    cp "$work/valid" "$metadata"
    load_profile
    cmp "$work/in/clang.profdata" "$work/out/clang.profdata"
    rm "$work/out/clang.profdata"
    for key in target llvm source seed instrumented workload sha256; do
        sed "s/^$key .*/$key invalid/" "$work/valid" > "$metadata"
        reject "$key"
    done
    cat "$work/valid" "$work/valid" > "$metadata"
    reject duplicate
    cp "$work/valid" "$metadata"
    echo 'changed' > "$work/in/clang.profdata"
    (cd "$work/in" && cmake -E tar cJf "$work/$target.tar.xz" -- clang.profdata)
    reject digest
    printf 'training data\n' > "$work/in/clang.profdata"
    echo "$target profile checks passed"
done

cat > "$work/names" <<'EOF'
:ir
llvm-project/lld/ELF/InputSection.cpp;local
# Func Hash:
llvm-project/lld/MachO/InputSection.cpp;local
# Func Hash:
src/driver.cpp;local
# Func Hash:
main
# Func Hash:
EOF
awk -f tools/profile-paths.awk "$work/names"
for prefix in /home/build D:/a/tonic 'D:\a\tonic' .; do
    if printf '%s\n' "$prefix/src/driver.cpp;local" '# Func Hash:' |
        awk -f tools/profile-paths.awk "$work/names" - 2>"$work/log"; then
        echo "accepted profile path under $prefix" >&2
        exit 1
    fi
done
