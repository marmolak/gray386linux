#!/usr/bin/env bash

set -e

# Prebuilt DOS program, see README.md. Test build only (/dos/im4gez).
DEST="${1:-../gray386/_test/dos}/im4gez"
mkdir -p "$DEST"
cp MAIN.EXE image.raw "$DEST/"
chmod 755 "$DEST/MAIN.EXE"
chmod 644 "$DEST/image.raw"
