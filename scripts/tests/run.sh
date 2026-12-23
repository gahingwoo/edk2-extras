#!/usr/bin/env bash
#
# Every check of the firmware that needs neither a board nor an EDK2 build.
#
#   scripts/tests/run.sh             all of them
#   scripts/tests/run.sh eqos acpi   those whose name has one of the words
#
# Needs gcc, make, git and python3, and a network for "consumers". A new test is a folder here with
# a Makefile that has a "run" target; it is found by itself.
#
# SPDX-License-Identifier: BSD-2-Clause-Patent
#
set -uo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
TOP="$(cd "$HERE/../.." && pwd)"
cd "$TOP" || exit 1
export PYTHONDONTWRITEBYTECODE=1
LOG="$(mktemp)"
trap 'rm -f "$LOG"' EXIT
names=() results=() times=() failed=0

wanted() {
    [ "${#WORDS[@]}" -eq 0 ] && return 0
    local w
    for w in "${WORDS[@]}"; do [[ "$1" == *"$w"* ]] && return 0; done
    return 1
}

run() {     # name, command...
    local name="$1" start result=ok
    shift
    wanted "$name" || return 0
    start=$(date +%s%N)
    "$@" >"$LOG" 2>&1 || { result=FAIL; failed=1; }
    names+=("$name") results+=("$result")
    times+=("$(( ($(date +%s%N) - start) / 1000000 ))")
    echo "== $name: $result"
    if [ "$result" = FAIL ]; then
        tail -n 200 "$LOG"
        echo "   again: $*"
    else
        grep -E '^known:' "$LOG"
    fi
    return 0
}

WORDS=("$@")
run strings-and-font python3 scripts/gen-zh-hans-font.py check
run consumers        python3 "$HERE/consumers.py"
for mk in "$HERE"/*/Makefile; do
    [ -f "$mk" ] || continue
    dir="$(dirname "$mk")"
    name="$(basename "$dir")"
    [ "$name" = HostTest ] && name="$(basename "$(dirname "$dir")")"
    run "$name" make -s -C "$dir" run
done

{
    echo
    echo "| test | result | seconds |"
    echo "| --- | --- | --- |"
    for i in "${!names[@]}"; do
        printf '| %s | %s | %d.%d |\n' "${names[$i]}" "${results[$i]}" "$((times[i] / 1000))" "$((times[i] % 1000 / 100))"
    done
} | tee -a "${GITHUB_STEP_SUMMARY:-/dev/null}"
[ "${#names[@]}" -gt 0 ] || { echo "no test of that name"; exit 1; }
exit "$failed"
