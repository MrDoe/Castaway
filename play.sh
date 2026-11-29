#!/usr/bin/env bash
# Build if needed, then play. Extra arguments go to the game (--new-game, --windowed).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
[[ -f "$ROOT/build/build.ninja" ]] ||
  cmake -S "$ROOT" -B "$ROOT/build" -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C "$ROOT/build" voxelforge vf_shaders
exec "$ROOT/build/voxelforge" --game --scenery LighthouseIsle "$@"
