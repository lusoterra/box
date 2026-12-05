#!/usr/bin/env bash
# Compiler launcher wrapper that keeps ccache inside the checkout.
#
# Build scripts point CMAKE_C/CXX_COMPILER_LAUNCHER here instead of `ccache`
# so every object lands in <repo>/.ccache (gitignored) no matter which shell
# or build directory invokes the compiler. Safe to call without arguments
# from CMake; extra args are forwarded to ccache unchanged.
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
cache="$root/.ccache"
export CCACHE_DIR="$cache"
export CCACHE_CONFIGPATH="$cache/ccache.conf"

mkdir -p "$cache"
if [[ ! -f "$CCACHE_CONFIGPATH" ]]; then
	printf 'max_size = 20G\n' >"$CCACHE_CONFIGPATH"
fi
# AUTOMOC touches headers on every build, which invalidates ccache's direct
# mode: every hit then re-preprocesses the Qt headers (~10s instead of ~0.1s).
# The sources contain no __DATE__/__TIME__, so relaxing time macros is safe.
if ! grep -q '^sloppiness' "$CCACHE_CONFIGPATH"; then
	printf 'sloppiness = include_file_mtime,time_macros\n' >>"$CCACHE_CONFIGPATH"
fi

exec ccache "$@"
