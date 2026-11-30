Tests of the i486 instruction emulator
======================================

The kernel emulates instructions an i386 does not have, for user space
(`arch/x86/kernel/i486_emu.c`, `i486_emu_decode.c`):

- `cmpxchg`, `xadd` (8, 16 and 32-bit, with or without `lock`) and
  `bswap`,
- the hint NOPs `0f 18 /r` .. `0f 1f /r`: `endbr32`/`endbr64`, the
  multi-byte `nopl`/`nopw`, `prefetch*`, `rdssp`.

| Test         | Checks                                                       |
|--------------|--------------------------------------------------------------|
| `cmpxchg`    | all addressing forms, flags, operand sizes, `lock` on a register |
| `xadd`       | the same for xadd                                            |
| `bswap`      | every register, including `%ebp` and `%esp`                  |
| `endbr32`    | endbr32 is skipped                                           |
| `hintnop`    | hint NOPs keep registers and flags and do not access memory  |
| `memsafe`    | SIGSEGV on bad addresses, read-only pages, copy-on-write after `fork()`, file mappings, operands crossing a page boundary, instructions at the end of a page |
| `singlestep` | the single-step trap comes right after an emulated instruction |
| `kmsg`       | a blocking `syslog(2)` read is woken up by a new message (percpu `this_cpu_xchg()` fix; needs root, stop klogd/syslogd first) |
| `decoder/`   | unit test of the instruction decoder, run on the build host  |

Every test prints `PASS`/`FAIL` per check and exits non-zero when a
check failed. `run_all.sh` runs them all (also with busybox `sh`).


Where the emulator actually runs
--------------------------------

Only on a CPU that raises #UD for these instructions:

- a real i386,
- [Bochs](https://bochs.sourceforge.io/) built with
  `--enable-cpu-level=3`.

**Not in QEMU**: its 486 model executes `cmpxchg`, `xadd` and `bswap`
natively and it treats the hint NOPs as NOPs on every CPU model, so
`run.sh` boots the system but does not test the emulator.

On any newer x86 the tests run natively. That is still useful: it
checks the tests and their expected values, since a real CPU is the
reference the emulator has to match.


Building and running
--------------------

The release image (`make` in `src`) does not contain the tests. To get
an image with them, run in `src`:

    make testbuild          # or: ./graybuild.sh --test

It builds everything as `make` does, installs the stripped tests into
`gray386/_test/test` (never into `gray386/_install`, the release
root), and builds the kernel with that directory added to the
initramfs, as `results/bzImage-test`. Only this build overrides
`CONFIG_INITRAMFS_SOURCE`; the next `make` builds the initramfs
without the tests again. On the target run:

    /test/run_all.sh

In the build environment the tests can also be built and run on their
own (they are built with `../gray386/bin/musl-gcc`, like the rest of
the user space):

    make            # build
    make check      # build and run here (natively, see above)

The decoder unit test needs only a host compiler:

    cd decoder
    make check          # or: make check SAN=1 (ASan + UBSan)
