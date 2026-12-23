llvm_tools() {
    printf 'llvm-tblgen clang-tblgen llvm-ar llvm-ranlib llvm-rc'
    case $1 in *macos | Darwin) printf ' llvm-libtool-darwin llvm-nm' ;; esac
}
