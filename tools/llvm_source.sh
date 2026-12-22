llvm_sources="cmake third-party llvm clang lld utils libc libunwind libcxx libcxxabi compiler-rt runtimes"

llvm_differs() {
    echo "$1 differs from the pinned LLVM commit $2:" >&2
    printf '%s\n' "$3" | sed 's/^/  /' >&2
    return 1
}

llvm_unmodified() {
    changes=$(git -C "$1" status --porcelain --untracked-files=all) || return 1
    [ -z "$changes" ] || llvm_differs "$1" "$2" "$changes"
}

llvm_paths_unmodified() {
    dir=$1
    commit=$2
    git_dir=$3
    paths=$4
    if [ -e "$dir/.git" ]; then
        git_dir=$(git -C "$dir" rev-parse --absolute-git-dir) || return 1
    elif [ -e "$git_dir" ]; then
        git_dir=$(git --git-dir="$git_dir" rev-parse --absolute-git-dir) || return 1
    else
        echo "$dir cannot be compared with the pinned LLVM commit $commit: it is not a git checkout" >&2
        return 1
    fi
    index=$(mktemp -d "${TMPDIR:-/tmp}/tonic.XXXXXX")
    changes=$(
        cd "$dir" || exit 1
        export GIT_DIR="$git_dir" GIT_WORK_TREE=. GIT_INDEX_FILE="$index/index"
        git read-tree "$commit" &&
            git diff --name-only --no-renames -- $paths &&
            git ls-files --others --exclude-standard -- $paths
    ) || { rm -rf "$index"; return 1; }
    rm -rf "$index"
    [ -z "$changes" ] || llvm_differs "$dir" "$commit" "$changes"
}

llvm_download() {
    for wait in 1 2 4 8 16 32; do
        git -C "$dir" "$@" && return
        sleep "$wait"
    done
    git -C "$dir" "$@"
}

llvm_checkout() {
    dir=$1
    tag=$2
    commit=$3

    if [ ! -d "$dir/.git" ]; then
        git init -q "$dir"
        git -C "$dir" remote add origin https://github.com/llvm/llvm-project.git
        git -C "$dir" config extensions.partialClone origin
        git -C "$dir" sparse-checkout init --cone
    fi
    if git -C "$dir" rev-parse -q --verify HEAD > /dev/null 2>&1; then
        llvm_unmodified "$dir" "$(git -C "$dir" rev-parse HEAD)" || return 1
    fi
    wanted=$(printf '%s\n' $llvm_sources | sort | tr '\n' ' ')
    current=$(git -C "$dir" sparse-checkout list 2>/dev/null | sort | tr '\n' ' ')
    if [ "$wanted" != "$current" ]; then
        llvm_download sparse-checkout set $llvm_sources || return 1
    fi
    if [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null || true)" != "$commit" ]; then
        llvm_download fetch --depth 1 --filter=blob:none origin tag "$tag" || return 1
        git -C "$dir" reset -q --hard
        llvm_download checkout -q "$tag" || return 1
    fi
    if [ "$(git -C "$dir" rev-parse HEAD)" != "$commit" ]; then
        echo "$tag is not $commit" >&2
        return 1
    fi
}
