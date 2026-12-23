#!/usr/bin/env bash
bash "$(dirname "$0")/probe-facets.sh" "$@"
exec bash "$(dirname "$0")/run.sh" "$@"
