#!/usr/bin/env bash
#
# Build Gray386linux: kernel headers, user space, and the kernel with
# its initramfs.
#
#   ./graybuild.sh          release image                 -> results/bzImage
#   ./graybuild.sh --test   image with the tests in /test -> results/bzImage-test

set -e

. ./lib/userspace.sh

TEST_BUILD=0
case "${1:-}" in
    "") ;;
    --test) TEST_BUILD=1 ;;
    *) echo "usage: $0 [--test]" >&2; exit 1 ;;
esac

# Install kernel headers
pushd ./build-kernel-env-with-nix/
	nix-shell --pure --command "make headers_install ARCH=i386 INSTALL_HDR_PATH=../gray386/"
popd

for U in ${USERSPACE[*]}; do
    pushd ./build-env-with-nix/
        nix-shell --pure --command "pushd ./${U}/ && ./graybuild.sh; popd"
    popd
done

KERNEL_ARGS=""
if [ "$TEST_BUILD" = 1 ]; then
    # The tests get their own initramfs source directory. They never go
    # to gray386/_install, so a release build cannot pick them up.
    rm -rf ./gray386/_test
    pushd ./build-env-with-nix/
        nix-shell --pure --command "make -C test clean && make -C test install INSTALL_DIR=../gray386/_test/test"
        # DOS test programs for emu2-vm86, in /dos.
        for D in dostest im4gez-dos-vga vlak-1.00; do
            nix-shell --pure --command "pushd ./${D}/ && ./graybuild.sh ../gray386/_test/dos && popd"
        done
    popd
    # Overrides .config for this build only. The next release build
    # regenerates the initramfs without the tests.
    KERNEL_ARGS="'CONFIG_INITRAMFS_SOURCE=./initramfs ../gray386/_install/ ../gray386/_test/'"
fi

# Build Linux kernel
pushd ./build-kernel-env-with-nix/
	nix-shell --pure --command "./graybuild.sh $KERNEL_ARGS"
popd

rm -rf ./results
mkdir ./results
if [ "$TEST_BUILD" = 1 ]; then
    cp ./linux-3.7.10/arch/i386/boot/bzImage ./results/bzImage-test
else
    cp ./linux-3.7.10/arch/i386/boot/bzImage ./results/bzImage
fi
