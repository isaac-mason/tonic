#!/usr/bin/env bash
set -u
[ -d results ] || { echo 'no host produced results' | tee -a "$GITHUB_STEP_SUMMARY"; exit 1; }
hosts=$(ls results | sed 's/^results-//')
echo "hosts with results: $hosts" | tee -a "$GITHUB_STEP_SUMMARY"
status=0
if [ "$(printf '%s\n' "$hosts" | wc -l)" -ne 6 ]; then
  echo "expected results from all six hosts" | tee -a "$GITHUB_STEP_SUMMARY"
  status=1
fi
for host in $hosts; do
  for name in determinism programs ubsan asan tsan; do
    file=results/results-$host/$name.txt
    if [ ! -s "$file" ]; then
      echo "missing $name results from $host" | tee -a "$GITHUB_STEP_SUMMARY"
      status=1
      continue
    fi
    case $name in
    determinism | programs) awk '{ $1 = $1; print }' "$file" | sort > "results/$host-$name.digests" ;;
    ubsan | asan | tsan) awk '{ print $1, $2, $4 }' "$file" | sort > "results/$host-$name.digests" ;;
    esac
  done
done
for name in determinism programs ubsan asan tsan; do
  reference=
  for host in $hosts; do
    file=results/$host-$name.digests
    [ -f "$file" ] || continue
    if [ -z "$reference" ]; then
      reference=$host
      continue
    fi
    if diff "results/$reference-$name.digests" "$file" > "results/$reference-$host-$name.diff"; then
      echo "$name: $host matches $reference" | tee -a "$GITHUB_STEP_SUMMARY"
    else
      echo "$name: $host differs from $reference" | tee -a "$GITHUB_STEP_SUMMARY"
      cat "results/$reference-$host-$name.diff"
      case "$name-$host" in
        asan-*-windows | tsan-*-windows)
          if grep -q 'macos' "results/$reference-$host-$name.diff"; then
            echo 'Mach-O sanitizer rpaths include the drive-qualified installation from GetModuleFileNameW (Windows/Path.inc:207-237).' >> "$GITHUB_STEP_SUMMARY"
          fi ;;
      esac
      status=1
    fi
  done
done
exit $status
