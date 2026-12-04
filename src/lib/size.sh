# Flags for small static binaries, used by tmux and the libraries linked
# into it (libevent, ncurses), on top of CFLAGS from build-env-with-nix
# (-Os). Each function and variable gets its own section, so that the
# linker drops the unused ones (--gc-sections); no unwind tables
# (.eh_frame), C programs without backtraces don't need them; the stack
# aligned to 4 bytes, not 16 (no SSE here). The final link puts the
# code and data segments next to each other, without page padding.
SIZE_CFLAGS="-ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -fno-unwind-tables -fno-ident -fmerge-all-constants -mpreferred-stack-boundary=2"
SIZE_LDFLAGS="-Wl,--gc-sections -Wl,-z,noseparate-code -Wl,--build-id=none"
