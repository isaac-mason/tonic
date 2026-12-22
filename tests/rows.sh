row_jobs() {
    row_cores=$(nproc 2> /dev/null || sysctl -n hw.ncpu 2> /dev/null || echo 2)
    if [ "$row_cores" -gt 4 ]; then row_cores=4; fi
    echo "${TONIC_TEST_JOBS:-$row_cores}"
}

begin_rows() {
    rows=$1
    rm -rf "$rows"
    mkdir -p "$rows"
    row_count=0
    echo 1 > "$rows/next"
}

row() {
    row_count=$((row_count + 1))
    printf '%s\n' "$@" > "$rows/$row_count.row"
}

print_rows() {
    while mkdir "$rows/printing" 2> /dev/null; do
        next_row=$(cat "$rows/next")
        while [ -f "$rows/$next_row.status" ]; do
            cat "$rows/$next_row.out"
            cat "$rows/$next_row.err" >&2
            next_row=$((next_row + 1))
        done
        echo "$next_row" > "$rows/next"
        rmdir "$rows/printing"
        [ -f "$rows/$next_row.status" ] || break
    done
}

work_rows() {
    row_index=0
    while [ "$row_index" -lt "$row_count" ]; do
        row_index=$((row_index + 1))
        [ -d "$rows" ] || return 0
        mkdir "$rows/$row_index.taken" 2> /dev/null || continue
        set --
        while IFS= read -r row_word; do set -- "$@" "$row_word"; done < "$rows/$row_index.row"
        set +e
        ( set -e; "$@" ) > "$rows/$row_index.out" 2> "$rows/$row_index.err" < /dev/null
        row_status=$?
        echo "$row_status" > "$rows/$row_index.ended"
        mv "$rows/$row_index.ended" "$rows/$row_index.status"
        print_rows
        set -e
    done
}

run_rows() {
    row_workers=
    row_worker=0
    row_limit=$(row_jobs)
    while [ "$row_worker" -lt "$row_limit" ]; do
        row_worker=$((row_worker + 1))
        work_rows &
        row_workers="$row_workers $!"
    done
    for row_worker in $row_workers; do wait "$row_worker" || true; done
    print_rows
    rows_failed=0
    row_index=0
    while [ "$row_index" -lt "$row_count" ]; do
        row_index=$((row_index + 1))
        if [ ! -f "$rows/$row_index.status" ]; then
            echo "rows: did not finish: $(tr '\n' ' ' < "$rows/$row_index.row")" >&2
            cat "$rows/$row_index.out" "$rows/$row_index.err" >&2 2> /dev/null || true
            rows_failed=$((rows_failed + 1))
        elif [ "$(cat "$rows/$row_index.status")" != 0 ]; then
            rows_failed=$((rows_failed + 1))
        fi
    done
}
