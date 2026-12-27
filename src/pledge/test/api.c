/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * test/api <case> [file]: pledge() and unveil() called by the program itself. Exits 0 when the
 * case's allowed part worked; the forbidden part kills it (SIGSYS) or exits 3 when it was not
 * stopped. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "pledge.h"

static int must(int ok, const char *what)
{
    if (!ok) { fprintf(stderr, "api: %s: %s (%s)\n", what, strerror(errno), pledge_errmsg()); _exit(2); }
    return 0;
}

int main(int argc, char **argv)
{
    const char *c = argc > 1 ? argv[1] : "", *file = argc > 2 ? argv[2] : "/etc/passwd";
    if (!strcmp(c, "uevent")) {   /* refused with an error, not killed */
        must(pledge("stdio unix route", NULL) == 0, "pledge");
        return socket(16, SOCK_RAW, 15) == -1 && errno == EPROTONOSUPPORT ? 0 : 3;
    }
    if (!strcmp(c, "undumpable") || !strcmp(c, "dumpable")) {   /* closing itself; opening again */
        must(pledge("stdio", NULL) == 0, "pledge");
        must(prctl(PR_SET_DUMPABLE, 0, 0, 0, 0) == 0 && prctl(PR_GET_DUMPABLE, 0, 0, 0, 0) == 0, "undumpable");
        if (!strcmp(c, "undumpable")) return 0;
        prctl(PR_SET_DUMPABLE, 1, 0, 0, 0);
        return 3;
    }
    if (!strcmp(c, "anonexec")) {
        must(pledge("stdio", NULL) == 0, "pledge");
        mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        return 3;
    }
    if (!strcmp(c, "anonexec-ok")) {
        must(pledge("stdio prot_exec", NULL) == 0, "pledge");
        return mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == MAP_FAILED;
    }
    if (!strcmp(c, "fileexec")) {
        int fd = open(file, O_RDONLY);
        must(fd >= 0, "open");
        must(pledge("stdio", NULL) == 0, "pledge");
        return mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE, fd, 0) == MAP_FAILED;
    }
    if (!strcmp(c, "fileexec-ok")) {
        int fd = open(file, O_RDONLY);
        must(fd >= 0, "open");
        must(pledge("stdio prot_exec", NULL) == 0, "pledge");
        return mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE, fd, 0) == MAP_FAILED;
    }
    if (!strcmp(c, "memfdexec")) {     /* a memfd is a file too: new code without prot_exec */
        must(pledge("stdio", NULL) == 0, "pledge");
        int fd = (int)syscall(SYS_memfd_create, "x", 0);
        must(fd >= 0 && write(fd, "\xc3", 1) == 1, "memfd");
        mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE, fd, 0);
        return 3;
    }
    if (!strcmp(c, "anonexec-fd")) {   /* an anonymous mapping with an fd given: still anonymous */
        int fd = open(file, O_RDONLY);
        must(fd >= 0, "open");
        must(pledge("stdio", NULL) == 0, "pledge");
        mmap(NULL, 4096, PROT_READ | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, fd, 0);
        return 3;
    }
    if (!strcmp(c, "mprotect")) {
        must(pledge("stdio", NULL) == 0, "pledge");
        void *m = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        must(m != MAP_FAILED, "mmap");
        mprotect(m, 4096, PROT_READ | PROT_EXEC);
        return 3;
    }
    if (!strcmp(c, "socket")) {
        must(pledge("stdio", NULL) == 0, "pledge");
        socket(AF_INET, SOCK_STREAM, 0);
        return 3;
    }
    if (!strcmp(c, "socket-inet")) {
        must(pledge("stdio inet", NULL) == 0, "pledge");
        return socket(AF_INET, SOCK_STREAM, 0) < 0;
    }
    if (!strcmp(c, "socket-plain"))    /* no pledge() of its own: under the pledge command */
        return socket(AF_INET, SOCK_STREAM, 0) < 0;
    if (!strcmp(c, "mptcp")) {         /* under the pledge command: dns allows plain TCP only */
        socket(AF_INET, SOCK_STREAM, 262 /* IPPROTO_MPTCP */);
        return 3;
    }
    if (!strcmp(c, "connect9")) {      /* exit 0: Landlock refused TCP to port 9 (EACCES) */
        struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(9),
                                .sin_addr.s_addr = htonl(0x7f000001)};
        int fd = socket(AF_INET, SOCK_STREAM, 0);
        must(fd >= 0, "socket");
        return !(connect(fd, (struct sockaddr *)&a, sizeof a) < 0 && errno == EACCES);
    }
    if (!strcmp(c, "socket-netlink")) {
        must(pledge("stdio inet unix", NULL) == 0, "pledge");
        socket(AF_NETLINK, SOCK_RAW, 0);
        return 3;
    }
    /* api sock <promises> <family> <type> <protocol>: exit 0 when the filter let the call through
     * (it may still fail: a packet socket needs root) */
    if (!strcmp(c, "sock") && argc > 5) {
        must(pledge(argv[2], NULL) == 0, "pledge");
        socket(atoi(argv[3]), atoi(argv[4]), atoi(argv[5]));
        return 0;
    }
    /* api ioctl <promises> <command, hex>: the same for an ioctl on /dev/null (it fails: ENOTTY) */
    if (!strcmp(c, "ioctl") && argc > 3) {
        int fd = open("/dev/null", O_RDONLY);
        must(fd >= 0, "open");
        must(pledge(argv[2], NULL) == 0, "pledge");
        ioctl(fd, (unsigned long)strtoul(argv[3], NULL, 16), NULL);
        return 0;
    }
    /* api ioctl-errno <promises> <command>: prints the errno the ioctl ended with */
    if (!strcmp(c, "ioctl-errno") && argc > 3) {
        int fd = open("/dev/null", O_RDONLY);
        must(fd >= 0, "open");
        must(pledge(argv[2], NULL) == 0, "pledge");
        errno = 0;
        ioctl(fd, (unsigned long)strtoul(argv[3], NULL, 16), NULL);
        printf("%d\n", errno);
        return 0;
    }
    if (!strcmp(c, "ioctl-plain") && argc > 2) {   /* under the pledge command, on stdin */
        ioctl(0, (unsigned long)strtoul(argv[2], NULL, 16), NULL);
        return 0;
    }
    if (!strcmp(c, "io_uring")) {      /* exit 0: refused with ENOSYS, not killed */
        must(pledge("stdio", NULL) == 0, "pledge");
        char params[120] = {0};
        return !(syscall(425 /* io_uring_setup */, 1, params) < 0 && errno == ENOSYS);
    }
    if (!strcmp(c, "inotify")) {       /* stdio rpath: watching a file */
        must(pledge("stdio rpath", NULL) == 0, "pledge");
        int fd = inotify_init1(IN_CLOEXEC);
        must(fd >= 0, "inotify_init1");
        int wd = inotify_add_watch(fd, file, IN_MODIFY);
        must(wd >= 0, "inotify_add_watch");
        return inotify_rm_watch(fd, wd) != 0;
    }
    if (!strcmp(c, "unshare-plain"))   /* no pledge() of its own: exit 0 when refused */
        return !(syscall(SYS_unshare, 0x10000000 /* CLONE_NEWUSER */) < 0 && errno == EPERM);
    /* the promise sandbox, under the pledge command */
    if (!strcmp(c, "userns-plain")) return syscall(SYS_unshare, 0x10000000 /* CLONE_NEWUSER */) != 0;
    if (!strcmp(c, "nft-plain"))       /* netlink's netfilter family (nf_tables): exit 0 when refused */
        return !(socket(16 /* AF_NETLINK */, SOCK_RAW, 12) < 0 && errno == ENOSYS);
    if (!strcmp(c, "setns-user")) return !(syscall(SYS_setns, -1, 0x10000000) < 0 && errno == EBADF);
    if (!strcmp(c, "setns-mnt")) return !(syscall(SYS_setns, -1, 0x20000) < 0 && errno == EBADF);
    if (!strcmp(c, "setns-net")) return !(syscall(SYS_setns, -1, 0x40000000) < 0 && errno == EBADF);
    if (!strcmp(c, "libseccomp")) {    /* its questions, in its order (system.c) */
        uint32_t kill = 0x80000000u;
        uint16_t sizes[3];
        must(pledge("stdio", NULL) == 0, "pledge");
        must(syscall(SYS_seccomp, 0, 1, NULL) == -1 && errno == EINVAL, "strict mode: EINVAL");
        must(syscall(SYS_seccomp, 1, 1, NULL) == -1 && errno == EFAULT, "filter flag: EFAULT");
        must(syscall(SYS_seccomp, 2, 0, &kill) == 0, "action available");
        must(syscall(SYS_seccomp, 3, 0, sizes) == 0, "notification sizes");
        return 0;
    }
    if (!strcmp(c, "sysv")) {          /* as if the kernel had none */
        must(pledge("stdio", NULL) == 0, "pledge");
        must(syscall(SYS_shmget, 0, 4096, 01600) == -1 && errno == ENOSYS, "shmget");
        must(syscall(SYS_semget, 0, 1, 01600) == -1 && errno == ENOSYS, "semget");
        must(syscall(SYS_msgget, 0, 01600) == -1 && errno == ENOSYS, "msgget");
        return 0;
    }
    if (!strcmp(c, "userns")) {        /* clone with CLONE_NEWUSER, even with proc */
        must(pledge("stdio proc", NULL) == 0, "pledge");
        syscall(SYS_clone, 0x10000000 | 17 /* CLONE_NEWUSER | SIGCHLD */, 0, 0, 0, 0);
        return 3;
    }
    if (!strcmp(c, "x32")) {
        must(pledge("stdio", NULL) == 0, "pledge");
        syscall(0x40000000 | SYS_getpid);
        return 3;
    }
    if (!strcmp(c, "setrlimit")) {
        struct rlimit r;
        must(pledge("stdio", NULL) == 0, "pledge");
        must(getrlimit(RLIMIT_NOFILE, &r) == 0, "getrlimit");
        setrlimit(RLIMIT_NOFILE, &r);
        return 3;
    }
    if (!strcmp(c, "tiocsti")) {
        char ch = 'x';
        must(pledge("stdio tty", NULL) == 0, "pledge");
        /* exit 0: refused (ENOTTY), the character never reaches the terminal */
        return !(ioctl(0, 0x5412 /* TIOCSTI */, &ch) < 0 && errno == ENOTTY);
    }
    if (!strcmp(c, "execpromises"))
        return !(pledge("stdio", "stdio") < 0 && errno == EINVAL);
    if (!strcmp(c, "unveil")) {        /* file readable, /etc/passwd not */
        must(unveil(file, "r") == 0, "unveil");
        must(pledge("stdio rpath", NULL) == 0, "pledge");
        must(open(file, O_RDONLY) >= 0, "open the unveiled file");
        return open("/etc/passwd", O_RDONLY) >= 0 ? 3 : errno == EACCES ? 0 : 2;
    }
    fprintf(stderr, "api: unknown case %s\n", c);
    return 2;
}
