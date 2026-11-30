#!/bin/sh
#
# Run the emulator tests given as arguments, or all test binaries next
# to this script. Works with busybox sh on the target.
# The exit status is the number of failed tests.

# No dirname: the image's busybox is built without it.
case "$0" in
    */*) cd "${0%/*}" || exit 1 ;;
esac

if [ $# -eq 0 ]; then
    for t in *; do
        [ -f "$t" ] && [ -x "$t" ] || continue
        case "$t" in
            *.sh) ;;
            *) set -- "$@" "$t" ;;
        esac
    done
fi

failed=0
for t in "$@"; do
    echo "=== $t"
    if ./"$t"; then
        echo "=== $t: OK"
    else
        echo "=== $t: FAILED"
        failed=$((failed + 1))
    fi
done

echo "=== $# tests, $failed failed"
exit "$failed"
