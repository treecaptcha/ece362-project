#!/usr/bin/env bash
set -euo pipefail

desktop_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
build_dir="${ECE362_UI_BUILD_DIR:-${TMPDIR:-/tmp}/ece362-qt-build}"

cmake -S "$desktop_dir" -B "$build_dir"
cmake --build "$build_dir" --parallel
exec "$build_dir/ece362-analyzer" "$@"
