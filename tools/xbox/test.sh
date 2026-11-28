#!/bin/sh
set -eu
repo=$(CDPATH= cd -- "$(dirname "$0")/../.." && pwd)
out=$(mktemp -d)
trap 'rm -f "$out/check_transport" "$out/check_le_identity" "$out/replay_le_map"; rmdir "$out"' EXIT
for name in check_transport check_le_identity replay_le_map; do
    cc -std=c99 -O1 -Wall -Wextra -Werror -Wno-unused-function \
        -I"$repo/tools" -I"$repo/emu68/src/alice/bt" \
        "$repo/tools/xbox/$name.c" -o "$out/$name"
done
"$out/check_transport"
"$out/check_le_identity"
"$out/replay_le_map" "$repo/tools/xbox/series-reference.hid"
