#!/bin/bash
# Sync the contest overlay into an openvela workspace.
# Usage: ./sync.sh /path/to/openvela_P4X_NEW_2
# Copies every file in overlay/ to the same relative path in the workspace
# (nuttx/... apps/... tools/...), overwriting upstream versions.
set -e
SRC="$(cd "$(dirname "$0")" && pwd)"
DST="${1:?usage: ./sync.sh <openvela workspace root>}"
cd "$SRC"
find . -type f ! -name "sync.sh" | while read -r f; do
  rel="${f#./}"
  mkdir -p "$DST/$(dirname "$rel")"
  cp "$f" "$DST/$rel"
  echo "  $rel"
done
echo "Overlay synced into $DST. Then: make olddefconfig && make depend && make -j8"
