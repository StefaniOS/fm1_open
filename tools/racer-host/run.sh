#!/bin/sh
# Build and run the headless FM-1 ARCADE tests (one binary per game); frames land in build/racer-host as PNG.
set -e
root="$(cd "$(dirname "$0")/../.." && pwd)"
out="$root/build/racer-host"
mkdir -p "$out"
for game in 1 2 3 4 5 6; do
  cc -std=c11 -O2 -fwrapv -Wall -Wextra -Werror -Wno-unused-function -DFM1_HOST_TEST -DGAME=$game \
    -I"$root/sdk/include" -I"$root/app" -I"$root/app/synth" -I"$root/web/engine" \
    "$root/tools/racer-host/racer_host.c" -o "$out/arcade_host_$game"
  "$out/arcade_host_$game" "$out"
done
if command -v sips >/dev/null 2>&1; then
  for f in "$out"/*.ppm; do sips -s format png "$f" --out "${f%.ppm}.png" >/dev/null 2>&1 || true; done
fi
