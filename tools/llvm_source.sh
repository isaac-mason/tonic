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

# git waits without end for a connection that stands still. This gives up, and git says "Operation too slow".
llvm_git() {
    git -C "$dir" -c http.lowSpeedLimit=1000 -c http.lowSpeedTime="${TONIC_STALL_SECONDS:-60}" "$@"
}

llvm_download() {
    began=$(date +%s)
    for wait in 1 2 4 8 16 32 last; do
        if llvm_git "$@"; then
            echo "LLVM's source: git $1 took $(($(date +%s) - began)) seconds" >&2
            return
        fi
        [ "$wait" != last ] || return 1
        echo "LLVM's source: git $1 failed after $(($(date +%s) - began)) seconds, trying again" >&2
        sleep "$wait"
    done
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
        llvm_git reset -q --hard || return 1
        llvm_download checkout -q "$tag" || return 1
    fi
    if [ "$(git -C "$dir" rev-parse HEAD)" != "$commit" ]; then
        echo "$tag is not $commit" >&2
        return 1
    fi
}
