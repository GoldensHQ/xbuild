#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"

cmake -S "$ROOT" -B "$ROOT/build" -DCMAKE_BUILD_TYPE=Release
cmake --build "$ROOT/build" --parallel

cd "$ROOT/swift"
# Static backend archives are linked by SwiftPM but are not tracked as inputs;
# remove the linked binary so a changed C++/Rust/ObjC library always relinks.
rm -f "$ROOT/swift/.build/release/xbuild"
swift build -c release

echo
echo "Built:"
echo "  backend: $ROOT/build/lib"
echo "  CLI:     $ROOT/swift/.build/release/xbuild"
