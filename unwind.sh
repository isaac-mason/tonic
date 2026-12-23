flags='-O2 -g -ffp-contract=off -fno-omit-frame-pointer -ffunction-sections -fdata-sections -Wl,-dead_strip -Wl,-exported_symbols_list,tests/programs/exports.list'
echo '_exported_by*' > tests/programs/exports.list
bad=0
for arch in arm64 x86_64; do
  t=aarch64; [ $arch = arm64 ] || t=x86_64
  for v in old new; do
    xcrun clang -arch $arch $flags macos-$v.c -o apple-$v; s=0; ./apple-$v || s=$?; echo "$arch apple $v: $s"
    $1 cc -target $t-macos.11.0 $flags macos-$v.c -o tonic-$v; s=0; ./tonic-$v || s=$?; echo "$arch tonic $v: $s"
    [ $v = old ] || [ $s = 0 ] || bad=1
  done
done
exit $bad
