#!/usr/bin/env bash
# Runs a script of this folder in the MSYS2 shell, whose login drops the environment.
set -eu
folder=$(cygpath -u "$(cd "$(dirname "$0")" && pwd -W)")
script=$1
shift
MSYSTEM=MSYS exec /c/msys64/usr/bin/bash.exe -lc 'exec env "$@"' bash PATH="/usr/local/bin:/usr/bin:/bin:$PATH" PY="$(cygpath -m "$(command -v python)")" \
    HOST="$HOST" W="$W" TONIC="$TONIC" TONIC_ROOT="$TONIC_ROOT" LOCALAPPDATA="${LOCALAPPDATA:-}" APPDATA="${APPDATA:-}" USERPROFILE="${USERPROFILE:-}" \
    TEMP="$(cygpath -m "${RUNNER_TEMP:?}")" TMP="$(cygpath -m "$RUNNER_TEMP")" GITHUB_STEP_SUMMARY="${GITHUB_STEP_SUMMARY:-/dev/null}" \
    WIDE_BUILD_SECONDS="${WIDE_BUILD_SECONDS:-5400}" WIDE_JOBS="${NUMBER_OF_PROCESSORS:-4}" \
    bash "$folder/$script" "$@"
