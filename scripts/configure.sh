#!/bin/sh
# Configures a build folder with Ninja (Peter 2026-12-01): scripts/configure.sh DIR [cmake arguments...]
#
# Why Ninja: Apple's /usr/bin/make (GNU Make 3.81) compares file times in whole seconds, so a source file changed in
# the same second as its last compile is never rebuilt and the build keeps the old code without a word. Ninja
# compares them to the nanosecond. CMakeLists.txt refuses make 3.x; this script moves an older Makefiles folder over
# (the cache and generator files go; built apps, test logs and the fetched sources stay).
set -eu
repo=$(cd "$(dirname "$0")/.." && pwd)
dir=$1
shift
case $dir in /*) ;; *) dir=$repo/$dir ;; esac
if ! command -v ninja >/dev/null 2>&1; then
    echo "error: ninja is not installed (brew install ninja)" >&2
    exit 1
fi
if [ -f "$dir/CMakeCache.txt" ] && ! grep -q '^CMAKE_GENERATOR:INTERNAL=Ninja$' "$dir/CMakeCache.txt"; then
    echo "==> $dir: moving it from Makefiles to Ninja (a full rebuild this once)" >&2
    rm -rf "$dir/CMakeCache.txt" "$dir/CMakeFiles" "$dir"/_deps/*-subbuild "$dir"/_deps/*-build
fi
exec cmake -G Ninja -S "$repo" -B "$dir" "$@"
