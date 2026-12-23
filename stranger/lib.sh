out=${OUT:-/o}
log=$out/log.txt
table=$out/table.txt
tmpout=$(mktemp)
section() { printf '\n==================== %s\n' "$*" | tee -a "$log"; }
t() {
    label=$1; want=$2; line=$3; needle=${4:-}
    start=$(date +%s)
    sh -c "$line" > "$tmpout" 2>&1 < /dev/null; code=$?
    took=$(( $(date +%s) - start ))
    verdict=ok
    case $want in
        0) [ "$code" = 0 ] || verdict=BAD ;;
        fail) { [ "$code" -gt 0 ] && [ "$code" -lt 126 ]; } || verdict=BAD ;;
        any) verdict=note ;;
    esac
    if [ -n "$needle" ] && ! grep -qF -- "$needle" "$tmpout"; then verdict=BAD-text; fi
    {
        printf '\n### %s [%s, wanted %s]\n$ %s\n' "$label" "$verdict" "$want" "$line"
        head -n 40 "$tmpout" | cut -c1-600
        lines=$(wc -l < "$tmpout"); [ "$lines" -le 40 ] || echo "... ($lines lines)"
        printf '[exit %s, %ss]\n' "$code" "$took"
    } >> "$log"
    printf '%-9s exit %-4s %4ss  %s\n' "$verdict" "$code" "$took" "$label" | tee -a "$table"
}
