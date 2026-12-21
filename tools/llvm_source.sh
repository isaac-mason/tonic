llvm_sources="cmake third-party llvm clang lld utils libc libunwind libcxx libcxxabi compiler-rt runtimes"

llvm_checkout() {
    dir=$1
    tag=$2
    commit=$3
    patches=$4

    if [ ! -d "$dir/.git" ]; then
        git init -q "$dir"
        git -C "$dir" remote add origin https://github.com/llvm/llvm-project.git
        git -C "$dir" config extensions.partialClone origin
        git -C "$dir" sparse-checkout init --cone
    fi
    wanted=$(printf '%s\n' $llvm_sources | sort | tr '\n' ' ')
    current=$(git -C "$dir" sparse-checkout list 2>/dev/null | sort | tr '\n' ' ')
    if [ "$wanted" != "$current" ]; then
        git -C "$dir" sparse-checkout set $llvm_sources
    fi
    if [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null || true)" != "$commit" ]; then
        git -C "$dir" fetch --depth 1 --filter=blob:none origin tag "$tag"
        git -C "$dir" reset -q --hard
        git -C "$dir" checkout -q "$tag"
    fi
    if [ "$(git -C "$dir" rev-parse HEAD)" != "$commit" ]; then
        echo "$tag is not $commit" >&2
        return 1
    fi

    for patch in "$patches"/*.patch "$patches"/runtimes/*.patch "$patches"/cross/*.patch; do
        if [ ! -f "$patch" ]; then
            continue
        fi
        if git -C "$dir" apply --check "$patch" 2>/dev/null; then
            git -C "$dir" apply "$patch"
        elif ! git -C "$dir" apply --reverse --check "$patch" 2>/dev/null; then
            echo "$patch does not apply" >&2
            return 1
        fi
    done
}
