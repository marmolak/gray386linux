#!/usr/bin/env bash

set -e

export GR_CPUS=$(nproc --all)

# Extra arguments are passed to make, e.g. a CONFIG_INITRAMFS_SOURCE
# override for the test build (see ../graybuild.sh).
make -j"$GR_CPUS" ARCH=i386 "$@" bzImage
