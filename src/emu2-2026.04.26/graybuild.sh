#!/usr/bin/env bash

set -e

CC="$(realpath $PWD/../gray386/bin/musl-gcc)"

# CFLAGS come from the environment (build-env-with-nix), so that
# platform.mk can still append to them.

# emu2-vm86: runs the DOS program natively in the vm86 mode.
make clean
LDFLAGS="-static" make -j"$GR_CPUS" CC="$CC" CPU=vm86
strip emu2
mv emu2 ../gray386/_install/bin/emu2-vm86

# Wrapper that binfmt_misc runs for DOS programs.
cp dosrun.sh ../gray386/_install/bin/dosrun
chmod 755 ../gray386/_install/bin/dosrun

make clean
