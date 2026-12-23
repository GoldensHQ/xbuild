#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

cmake -S "$ROOT" -B "$ROOT/build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$ROOT/build" --parallel

echo
echo "Built:"
echo "  backend: $ROOT/build/lib"
echo "  CLI:     $ROOT/build/bin/xbuild"
