#!/usr/bin/env bash

set -e

PREFIX="$(realpath $PWD/../gray386)"
CC="$PREFIX/bin/musl-gcc"

# Small code for tmux, see ../lib/size.sh.
. ../lib/size.sh

# Static libncurses (terminfo only, no wide characters) for tmux, the
# headers go directly to include/, next to the musl ones. The terminal
# descriptions are read from /usr/share/terminfo.
# Link statically: the build runs its own helpers (report_offsets, tic)
# and the nix gcc wrapper would otherwise make them dynamic against the
# nix glibc.
./configure CC="$CC" CFLAGS="$CFLAGS $SIZE_CFLAGS" LDFLAGS="-static" --prefix="$PREFIX" \
    --disable-widec --enable-overwrite --without-shared --without-cxx \
    --without-cxx-binding --without-ada --without-manpages --without-tests --without-debug \
    --without-develop --without-gpm --disable-termcap \
    --enable-pc-files --with-pkg-config-libdir="$PREFIX/lib/pkgconfig" \
    --with-default-terminfo-dir=/usr/share/terminfo \
    --with-terminfo-dirs=/usr/share/terminfo \
    --disable-db-install --disable-home-terminfo

make -j"$GR_CPUS"
make install.libs install.includes

# Compiled descriptions of the terminals we need (console, serial,
# tmux itself and common terminal emulators), not the whole database.
mkdir -p ../gray386/_install/usr/share/terminfo
./progs/tic -x -o ../gray386/_install/usr/share/terminfo \
    -e linux,vt100,vt102,vt220,screen,screen-256color,tmux,tmux-256color,xterm,xterm-256color \
    misc/terminfo.src
