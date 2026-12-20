# In llvm-profdata's text format a function name precedes its hash.
{ sub(/\r$/, "") }
$0 == "# Func Hash:" && index(name, ";") {
    if (name ~ /^llvm-project\//) llvm++
    else if (name ~ /^src\//) driver++
    else {
        print "train: unexpected profile path: " substr(name, 1, index(name, ";") - 1) > "/dev/stderr"
        failed = 1
        exit 1
    }
}
{ name = $0 }
END {
    if (failed) exit 1
    if (!llvm || !driver) {
        print "train: missing LLVM or tonic profile paths" > "/dev/stderr"
        exit 1
    }
}
