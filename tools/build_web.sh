#!/bin/sh
# Builds the replay page into web/dist: compiles the engine, records a boids
# run (frames.bin + meta.json) and copies the static files.
# Emscripten is not used; the page replays recorded frames.
#   tools/build_web.sh [BUILD_DIR]
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
build=${1:-$here/out/release}
cmake -S "$here" -B "$build" -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build "$build" -j "${JOBS:-4}" --target wrenhollow
mkdir -p "$here/web/dist"
"$build/wrenhollow" record --out "$here/web/dist" --frames 300 --threads 4
cp "$here/web/index.html" "$here/web/style.css" "$here/web/app.js" "$here/web/dist/"
echo "page ready in web/dist"
