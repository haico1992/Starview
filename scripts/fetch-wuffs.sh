#!/bin/sh
# Fetch the single-file wuffs C library used by WuffsImpl.cpp.
# third_party/wuffs is a git submodule; GitHub source tarballs do not include
# submodules, so this fetches the exact pinned file (and its licenses) instead
# of cloning the whole 32 MB repo.
set -e
PIN=3f03a885b4aedf236fa52e8cb94baf3fa2ef9a24
DEST="$(dirname "$0")/../third_party/wuffs"
if [ -f "$DEST/release/c/wuffs-v0.4.c" ]; then
    echo "wuffs already present"
    exit 0
fi
mkdir -p "$DEST/release/c"
BASE="https://raw.githubusercontent.com/google/wuffs/$PIN"
curl -fsSL "$BASE/release/c/wuffs-v0.4.c" -o "$DEST/release/c/wuffs-v0.4.c"
curl -fsSL "$BASE/LICENSE" -o "$DEST/LICENSE"
curl -fsSL "$BASE/LICENSE-APACHE" -o "$DEST/LICENSE-APACHE"
curl -fsSL "$BASE/LICENSE-MIT" -o "$DEST/LICENSE-MIT"
echo "wuffs fetched: $PIN"
