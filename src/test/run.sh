#!/usr/bin/env bash
#
# Boot the built kernel and initramfs in QEMU.
#
# This does NOT exercise the i486 instruction emulator: QEMU's 486
# model executes cmpxchg, xadd and bswap natively, and QEMU treats the
# hint NOPs (endbr32, nopl, ...) as NOPs on every CPU model. See
# README.md for where the emulator really runs.

set -e

cd "$(dirname "$0")/../linux-3.7.10"

#DEBUG="-s -S"
MEM="${MEM:-7808k}"

exec qemu-system-i386 -M microvm $DEBUG -cpu 486 -m "$MEM" \
    -initrd usr/initramfs_data.cpio.gz -kernel arch/i386/boot/bzImage \
    -nographic -append "console=ttyS0" -serial mon:stdio
