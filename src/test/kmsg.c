/*
 * A blocking read of the kernel log must wake up on a new message.
 *
 * Regression test for the M386 this_cpu_xchg() fix in percpu.h: the
 * broken this_cpu_xchg() never cleared printk_pending, so printk_tick()
 * never woke up log_wait, and blocking readers of syslog(2), /proc/kmsg
 * and /dev/kmsg (klogd, dmesg -w) never got new messages.
 *
 * Needs root. A running klogd/syslogd reading the kernel log competes
 * for the messages, so stop it first.
 */
#include "emu_test.h"
#include <errno.h>
#include <fcntl.h>
#include <sys/klog.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <unistd.h>

#define SYSLOG_ACTION_READ          2
#define SYSLOG_ACTION_SIZE_UNREAD   9

#define MESSAGE     "emu-test: kmsg wakeup"

static int open_kmsg(void)
{
    const char *dirs[] = { "/tmp", "." };
    char path[64];
    unsigned int i;
    int fd;

    fd = open("/dev/kmsg", O_WRONLY);
    if (fd >= 0)
        return fd;

    /* No devtmpfs and no /dev/kmsg in the initramfs: make a node. */
    for (i = 0; i < 2; i++) {
        snprintf(path, sizeof(path), "%s/.emu_test_kmsg", dirs[i]);
        unlink(path);
        if (mknod(path, S_IFCHR | 0600, makedev(1, 11)))
            continue;
        fd = open(path, O_WRONLY);
        unlink(path);
        if (fd >= 0)
            return fd;
    }
    return -1;
}

static void on_alarm(int sig)
{
    (void) sig;
}

int main(int argc, char **argv)
{
    static char buf[16384];
    struct sigaction sa;
    int fd, n, status;
    pid_t pid;

    (void) argc;
    (void) argv;

    if (geteuid() != 0) {
        printf("SKIP: kmsg: needs root\n");
        return EXIT_SUCCESS;
    }

    /* Read what is already there, so the next read has to block. */
    while ((n = klogctl(SYSLOG_ACTION_SIZE_UNREAD, NULL, 0)) > 0)
        klogctl(SYSLOG_ACTION_READ, buf, sizeof(buf));
    if (n < 0) {
        printf("SKIP: kmsg: syslog(2): %s\n", strerror(errno));
        return EXIT_SUCCESS;
    }

    fd = open_kmsg();
    if (!CHECK("open /dev/kmsg", fd >= 0))
        return emu_test_done("kmsg");

    pid = fork();
    if (pid == 0) {
        sleep(1);
        if (write(fd, "<6>" MESSAGE "\n", sizeof("<6>" MESSAGE "\n") - 1) < 0)
            _exit(1);
        _exit(0);
    }
    close(fd);

    /* Interrupt the read if it is never woken up. */
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_alarm;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGALRM, &sa, NULL);
    alarm(5);

    n = klogctl(SYSLOG_ACTION_READ, buf, sizeof(buf) - 1);
    alarm(0);

    CHECK("blocking syslog read woken up", n > 0);
    if (n > 0) {
        buf[n] = '\0';
        CHECK("got the new message", strstr(buf, MESSAGE) != NULL);
    }

    waitpid(pid, &status, 0);
    CHECK("message written", WIFEXITED(status) && WEXITSTATUS(status) == 0);

    return emu_test_done("kmsg");
}
