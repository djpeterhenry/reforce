#!/bin/sh
# Builds, then runs the unit tests (ctest, 8 at a time) and keeps a record of every run, so a flaky failure can be explained later.
#
#   scripts/test.sh [ctest arguments...]        e.g. scripts/test.sh -R sync     scripts/test.sh -j 1
#
# Each run writes to ~/Library/Logs/reforce/tests/ (outside build/, which a full rebuild wipes):
#   ctest-STAMP.log       what the machine was doing (git HEAD, load average, free memory, the busiest processes,
#                         whether a reforce app is running and sharing the GPU), the ctest output with every failing
#                         test's own output, and, after a failure, the same tests rerun on their own
#   ctest-STAMP.full.log  every test's full output, passing ones too (ctest's LastTest.log), kept after a failure
#   history.tsv           one line a run: stamp, HEAD, -j, load, result, failed tests, how they did alone
# A failed test is rerun alone (-j 1) up to 5 times: passing alone points at contention (timing budgets, the shared
# GPU, parallel tests); failing alone is a real bug. The exit status is the first run's.
set -u

repo=$(cd "$(dirname "$0")/.." && pwd)
build=${REFORCE_BUILD:-$repo/build}
logs=$HOME/Library/Logs/reforce/tests
mkdir -p "$logs"
stamp=$(date +%Y%m%d-%H%M%S)
log=$logs/ctest-$stamp.log

# -j 8 unless the arguments give a parallel level.
jobs=8
for a in "$@"; do
    case $a in -j*|--parallel*) jobs=given ;; esac
done
if [ "$jobs" = given ]; then set -- "$@"; else set -- -j "$jobs" "$@"; fi

machine() {
    echo "load average: $(sysctl -n vm.loadavg)"
    memory_pressure -Q 2>/dev/null | grep -i "free percentage" || true
    echo "reforce apps running (share the GPU):"
    apps=$(pgrep -fl "reforce.app/Contents/MacOS/reforce")
    if [ -n "$apps" ]; then echo "$apps" | sed 's/^/  /'; else echo "  none"; fi
    echo "busiest processes (% CPU):"
    ps -Ao pcpu=,comm= -r | head -6 | sed 's/^/  /'
}

{
    echo "== scripts/test.sh $stamp"
    echo "HEAD $(git -C "$repo" rev-parse --short HEAD) ($(git -C "$repo" status --porcelain --untracked-files=no | wc -l | tr -d ' ') files changed)"
    echo "ctest $*"
    machine
    echo
} > "$log"

# Build first, so the tests always run what the sources say (Peter 2026-12-01: never an older binary).
echo "building $build ..."
if ! { "$repo/scripts/configure.sh" "$build" && cmake --build "$build"; } >> "$log" 2>&1; then
    tail -40 "$log"
    echo "build failed: nothing tested (log: $log)"
    exit 1
fi

rc=$logs/.rc-$stamp
{ ctest --test-dir "$build" --output-on-failure "$@"; echo $? > "$rc"; } 2>&1 | tee -a "$log"
status=$(cat "$rc" 2>/dev/null || echo 1)
rm -f "$rc"
failed=$(sed 's/^[0-9]*://' "$build/Testing/Temporary/LastTestsFailed.log" 2>/dev/null | tr '\n' ' ' | sed 's/ $//')
[ "$status" = 0 ] && failed=""

alone=""
if [ "$status" != 0 ]; then
    cp "$build/Testing/Temporary/LastTest.log" "$logs/ctest-$stamp.full.log" 2>/dev/null
    {
        echo
        echo "== after the failure"
        machine
    } >> "$log"
    for t in $failed; do
        echo "== $t alone (-j 1, up to 5 runs)" | tee -a "$log"
        if ctest --test-dir "$build" -R "^$t\$" -j 1 --output-on-failure --repeat until-fail:5 >> "$log" 2>&1; then
            r="$t: passed 5 of 5 alone (contention?)"
        else
            r="$t: FAILED alone (a real failure)"
        fi
        echo "$r" | tee -a "$log"
        alone="$alone${alone:+; }$r"
    done
fi

[ -f "$logs/history.tsv" ] || printf 'stamp\thead\tjobs\tload\tresult\tfailed\talone\n' > "$logs/history.tsv"
printf '%s\t%s\t%s\t%s\t%s\t%s\t%s\n' "$stamp" "$(git -C "$repo" rev-parse --short HEAD)" "$jobs" \
    "$(sysctl -n vm.loadavg | tr -d '{}' | awk '{print $1}')" "$([ "$status" = 0 ] && echo pass || echo FAIL)" \
    "$failed" "$alone" >> "$logs/history.tsv"

# Keep the last 100 runs' logs.
ls -1t "$logs"/ctest-*.log 2>/dev/null | tail -n +101 | while read -r f; do rm -f "$f"; done

echo "log: $log"
[ "$status" = 0 ] || echo "failed: $failed${alone:+ ($alone)}"

# Song-title cleaning is one rule with djtools (names.py): with a djtools checkout next to this one, its cases file
# and this copy must be the same, or the two would drift apart without a failing test.
djtools_cases=${DJTOOLS_DIR:-$repo/../djtools}/tests/golden/title_cleaning.json
if [ -f "$djtools_cases" ] && ! cmp -s "$djtools_cases" "$repo/tests/data/title_cleaning.json"; then
    echo "tests/data/title_cleaning.json differs from djtools' ($djtools_cases): copy it over, then make both pass"
    status=1
fi
exit "$status"
