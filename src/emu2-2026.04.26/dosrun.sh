#!/bin/sh
#
# Runs a DOS program with emu2-vm86. binfmt_misc (see /etc/init.d/rc)
# calls it for EXE and COM files as
#
#   dosrun /path/PROG.EXE args...
#
# C: stays the current directory, so relative file names in the
# arguments work. When the program lives elsewhere, its directory
# becomes drive D: and the program sees itself as D:\PROG.EXE, so it
# finds the files installed next to it. EMU2_DRIVE_D or EMU2_PROGNAME
# set by the user are kept.
#
# Without EMU2_VGA the program gets the real VGA card (EMU2_VGA=1) when
# it runs on a Linux text console (/dev/ttyN, no framebuffer) and the
# user can read /dev/mem. Everywhere else (tmux, ssh, serial line) the
# emulated text screen is used. EMU2_VGA set by the user is kept.

if [ $# -lt 1 ]; then
    echo "usage: dosrun PROGRAM [ARGS...]" >&2
    exit 1
fi

prog="$1"
shift

case "$prog" in
*/*) dir="${prog%/*}"; dir="${dir:-/}" ;;
*) dir=. ;;
esac

if [ -z "$EMU2_DRIVE_D" ] && [ -z "$EMU2_PROGNAME" ] &&
   [ "$(realpath "$dir")" != "$(realpath .)" ]; then
    export EMU2_DRIVE_D="$dir"
    export EMU2_PROGNAME="D:\\$(echo "${prog##*/}" | tr a-z A-Z)"
fi

if [ -z "${EMU2_VGA+x}" ] && [ -z "$TMUX" ] && [ -r /dev/mem ] &&
   [ ! -e /sys/class/graphics/fb0 ]; then
    case "$(readlink /proc/self/fd/0)" in
    /dev/tty[0-9]*) export EMU2_VGA=1 ;;
    esac
fi

exec /bin/emu2-vm86 "$prog" "$@"
