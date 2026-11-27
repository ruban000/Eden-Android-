#!/usr/bin/env bash
# Source before ./gradlew so ninja + ccache match .ci/android/build.sh.
export CMAKE_BUILD_PARALLEL_LEVEL="${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc 2>/dev/null || echo 4)}"
export CCACHE_DIR="${CCACHE_DIR:-$HOME/.cache/ccache}"
export CCACHE_MAXSIZE="${CCACHE_MAXSIZE:-10G}"
mkdir -p "${CCACHE_DIR}"