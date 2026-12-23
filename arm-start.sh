set -u
mkdir -p cp; cp -a "$(dirname "$NEW")" cp/new; cp -a "$(dirname "$OLD")" cp/old
python3 -B arm-start.py "$NEW" "$OLD"
for s in new old; do
  t=cp/$s/tonic; echo "#### $s"; ls -l "$t"
  readelf -lW "$t" | grep -E "LOAD|RELRO|INTERP|DYNAMIC"
  readelf -SW "$t" | grep -E " \.(text|rodata|data|bss|data\.rel\.ro|rela\.dyn|relr\.dyn|init_array|got|eh_frame|dynstr|tdata|tbss) "
  readelf -dW "$t" | grep -E "NEEDED|FLAGS|RELACOUNT|RELR"
  strace -f -r "$t" --version > "$s.strace" 2>&1; wc -l "$s.strace"
  strace -f "$t" --version 2>&1 | grep -vE "^(tonic|Target)" | sed 's/0x[0-9a-f]*/X/g' > "$s.calls"
  "$t" --version
  perf stat -r 200 -e task-clock,page-faults,instructions,cycles "$t" --version 2>&1 >/dev/null | grep -E "task|fault|instr|cycl"
  valgrind --version >/dev/null 2>&1 && valgrind --tool=callgrind --callgrind-out-file="$s.cg" "$t" --version >/dev/null 2>"$s.err"; tail -2 "$s.err"
  callgrind_annotate "$s.cg" 2>/dev/null | sed -n '/Ir/,$p' | head -40 | cut -c1-170
done
echo "#### calls"; diff old.calls new.calls
echo "#### new trace"; tail -45 new.strace
