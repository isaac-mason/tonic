#!/usr/bin/env bash
set -euo pipefail

case "$1" in
    collect)
        gh run view "$BUILD_RUN_ID" -R "$GITHUB_REPOSITORY" \
          --json jobs,attempt,createdAt,updatedAt,conclusion,headSha,databaseId,workflowName > run.tmp
        for attempt in $(seq "$(jq .attempt run.tmp)"); do
          gh api --paginate "repos/$GITHUB_REPOSITORY/actions/runs/$BUILD_RUN_ID/attempts/$attempt/jobs?per_page=100" \
            --jq '.jobs[] | {name, started_at, conclusion}' | jq -s . || exit 1
        done > attempts.tmp
        jq --slurpfile attempts attempts.tmp '.attempts = $attempts' run.tmp > run.json
        rm run.tmp attempts.tmp
        status=0
        # New gh versions reject ANSI in job logs even when piped. Only the
        # numeric job count leaves the filter. Older gh lacks the flag.
        set --
        if gh api --help | grep -F -- '--allow-escape-sequences' > /dev/null; then
          set -- --allow-escape-sequences
        fi
        for id in $(jq -r '.jobs[] | select(.name | split(" / ") | last | startswith("build (")) | select(.status == "completed") | .databaseId' run.json); do
          gh api "$@" "repos/$GITHUB_REPOSITORY/actions/jobs/$id/logs" \
            | sed -n 's/.*TONIC_JOBS: \([0-9]*\).*/\1/p' | awk 'NR==1 {print}' > "cores-$id" || status=1
          test -s "cores-$id" || status=1
        done
        exit "$status"
        ;;
    publish)
        set --
        if [ -s run.json ]; then set -- run.json; fi
        "$(dirname "$0")/../bar.sh" --summary results "$@" | tee -a scoreboard.md "$GITHUB_STEP_SUMMARY"
        ;;
    *)
        echo "usage: tests/bar/ci.sh collect | publish" >&2
        exit 2
        ;;
esac
