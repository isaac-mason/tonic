#!/usr/bin/env bash
set -euo pipefail

case "$1" in
    collect)
        gh run view "$BUILD_RUN_ID" -R "$GITHUB_REPOSITORY" \
          --json jobs,createdAt,updatedAt,conclusion,headSha,databaseId,workflowName > run.tmp
        mv run.tmp run.json
        status=0
        printf '%s\n' "$EXTRA" > stage2.txt
        if jq -e 'any(.jobs[]; .name == "identity / compare")' run.json > /dev/null; then
          if gh run download "$BUILD_RUN_ID" -R "$GITHUB_REPOSITORY" --name stage2 --dir identity; then
            cat identity/*.txt >> stage2.txt
          else
            status=1
          fi
        fi
        # New gh versions reject ANSI in job logs even when piped. Only the
        # numeric job count leaves the filter. Older gh lacks the flag.
        set --
        if gh api --help | grep -F -- '--allow-escape-sequences' > /dev/null; then
          set -- --allow-escape-sequences
        fi
        for id in $(jq -r '.jobs[] | select(.name | startswith("build (")) | .databaseId' run.json); do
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
