#!/usr/bin/env bash
#
# Small DOS test programs for emu2-vm86, built only by the test build
# (graybuild.sh --test). They go to /dos in the test image.

set -e

DEST="${1:-../gray386/_test/dos}"

make clean
make
mkdir -p "$DEST"
cp BENCH.COM VIDEO.COM CPU386.COM HELLO.EXE VGA13.COM KEYS.COM PIT.COM "$DEST/"
# Executable, so that they run directly through binfmt_misc.
chmod 755 "$DEST"/*
make clean
