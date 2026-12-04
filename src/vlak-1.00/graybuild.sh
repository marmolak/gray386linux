#!/usr/bin/env bash

set -e

# Prebuilt DOS program, see README.md. Test build only (/dos/vlak).
DEST="${1:-../gray386/_test/dos}/vlak"
mkdir -p "$DEST"
cp VLAK.COM "$DEST/"
chmod 755 "$DEST/VLAK.COM"
