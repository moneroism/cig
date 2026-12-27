/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 moneroism
 * pledge.c - OpenBSD's pledge(2) and unveil(2) on Linux (x86_64).
 *
 * pledge: every promise allows a set of system calls, some only with certain arguments (open
 * flags, mmap/mprotect protection, socket families, ioctl and fcntl commands, clone flags).
 * They become one seccomp filter; anything else kills the process (or fails with ENOSYS with
 * the promise "error"). seccomp sees only numbers, never what a pointer points to: paths are
 * Landlock's job.
 * unveil: the paths and their permissions (r w x c) become one Landlock ruleset; everything
 * else in the filesystem is out of reach. Landlock also keeps signals and abstract unix sockets
 * inside the sandbox (ABI 6) unless "proc" or "unix" is promised, and with "dns" but no "inet"
 * allows TCP only to port 53 (ABI 4; Landlock has no rules for UDP yet). */
#include <errno.h>
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/landlock.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "pledge.h"

#ifndef __x86_64__
#error "pledge: x86_64 only (the system call table is x86_64's)"
#endif

/* x86_64 numbers of calls older C library headers may not name */
#ifndef SYS_close_range
#define SYS_close_range 436
#endif
#ifndef SYS_open_tree
#define SYS_open_tree 428
#endif
#ifndef SYS_clone3
#define SYS_clone3 435
#endif
#ifndef SYS_openat2
#define SYS_openat2 437
#endif
#ifndef SYS_faccessat2
#define SYS_faccessat2 439
#endif
#ifndef SYS_epoll_pwait2
#define SYS_epoll_pwait2 441
#endif
#ifndef SYS_fchmodat2
#define SYS_fchmodat2 452
#endif
#ifndef SYS_landlock_create_ruleset
#define SYS_landlock_create_ruleset 444
#define SYS_landlock_add_rule 445
#define SYS_landlock_restrict_self 446
#endif
#ifndef SYS_rseq
#define SYS_rseq 334
#endif
#ifndef SYS_mlock2
#define SYS_mlock2 325
#endif
#ifndef SYS_pidfd_send_signal
#define SYS_pidfd_send_signal 424
#endif
#ifndef SYS_pidfd_open
#define SYS_pidfd_open 434
#endif
#ifndef SYS_futex_waitv
#define SYS_futex_waitv 449
#endif

/* constants defined here: the headers that have them conflict with each other */
#define X_TMPFILE   020000000           /* __O_TMPFILE */
#ifndef O_PATH
#define O_PATH      010000000
#endif
#define X_EMPTYPATH 0x1000              /* AT_EMPTY_PATH */
#define X_THREAD    0x00010000u         /* CLONE_THREAD */
#define X_NEWNS     (0x00020000u | 0x02000000u | 0x04000000u | 0x08000000u | 0x10000000u | \
                     0x20000000u | 0x40000000u | 0x00000080u)   /* every CLONE_NEW* */
#define X_X32       0x40000000u         /* __X32_SYSCALL_BIT */
#define RDONLY_MASK ((uint32_t)(O_ACCMODE | O_CREAT | O_TRUNC | X_TMPFILE))
#define CREATE_MASK ((uint32_t)(O_CREAT | X_TMPFILE))

static char errmsg[512];
const char *pledge_errmsg(void) { return errmsg; }

/* ---- the promises ------------------------------------------------------------------------ */

static const struct { const char *name; int bit; } names[] = {
    {"stdio", P_STDIO}, {"rpath", P_RPATH}, {"wpath", P_WPATH}, {"cpath", P_CPATH},
    {"dpath", P_DPATH}, {"tmppath", P_TMPPATH}, {"inet", P_INET}, {"unix", P_UNIX},
    {"dns", P_DNS}, {"getpw", P_GETPW}, {"proc", P_PROC}, {"exec", P_EXEC}, {"id", P_ID},
    {"tty", P_TTY}, {"fattr", P_FATTR}, {"chown", P_CHOWN}, {"flock", P_FLOCK},
    {"prot_exec", P_PROT_EXEC}, {"settime", P_SETTIME}, {"error", P_ERROR},
    /* the network configuration, packet sockets, graphics and the virtual terminals: what
     * services like udhcpc, seatd and compositors need (docs/pledge.md) */
    {"route", P_ROUTE}, {"wroute", P_WROUTE}, {"bpf", P_BPF}, {"drm", P_DRM}, {"vt", P_VT},
    {"sandbox", P_SANDBOX},
    /* accepted, nothing more to allow on Linux: what they cover is already in other promises */
    {"sendfd", -1}, {"recvfd", -1}, {"ps", -1}, {"vminfo", -1}, {"mcast", -1},
    {"unveil", -1},          /* Landlock calls only narrow: always allowed */
};

int pledge_parse(const char *promises, uint64_t *set)
{
    *set = 0;
    const char *p = promises;
    while (*p) {
        while (*p == ' ' || *p == '\t') p++;
        size_t n = strcspn(p, " \t");
        if (!n) break;
        size_t i;
        for (i = 0; i < sizeof names / sizeof names[0]; i++)
            if (strlen(names[i].name) == n && !strncmp(names[i].name, p, n)) break;
        if (i == sizeof names / sizeof names[0]) {
            snprintf(errmsg, sizeof errmsg, "unknown or unsupported promise: %.*s", (int)n, p);
            errno = EINVAL;
            return -1;
        }
        if (names[i].bit >= 0) *set |= PBIT(names[i].bit);
        p += n;
    }
    return 0;
}

/* ---- the system calls each promise allows -------------------------------------------------- */

/* an argument test: (low 32 bits of arg & mask) == val (or != with ne); wide: all 64 bits == val */
struct cond { unsigned char arg, ne, wide; uint32_t mask; uint64_t val; };
struct rule {
    int promise;
    int nr;
    const char *name;
    int err;                 /* 0: allow; else fail with this errno */
    int n;
    struct cond c[2];
};

#define A(p, s)                 {p, SYS_##s, #s, 0, 0, {{0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}}}
#define E(p, s, e)              {p, SYS_##s, #s, e, 0, {{0, 0, 0, 0, 0}, {0, 0, 0, 0, 0}}}
#define EQ(p, s, a, m, v)       {p, SYS_##s, #s, 0, 1, {{a, 0, 0, m, v}, {0, 0, 0, 0, 0}}}
#define EQE(p, s, a, m, v, e)   {p, SYS_##s, #s, e, 1, {{a, 0, 0, m, v}, {0, 0, 0, 0, 0}}}
#define WIDE(p, s, a, v)        {p, SYS_##s, #s, 0, 1, {{a, 0, 1, 0, v}, {0, 0, 0, 0, 0}}}
#define ALL 0xffffffffu

/* ioctl and fcntl commands */
#define IOC(p, x) EQ(p, ioctl, 1, ALL, x)
#define FCN(p, x) EQ(p, fcntl, 1, ALL, x)
/* opens: open(path, flags) has the flags in argument 1, openat(dir, path, flags) in 2 */
#define OPENS(p, m, v) EQ(p, open, 1, m, v), EQ(p, openat, 2, m, v)
#define SOCKET(p, family) EQ(p, socket, 0, ALL, family)
/* socket(family, type, protocol) for dns: the protocol too */
#define DNSSOCK(family, proto) \
    {P_DNS, SYS_socket, "socket", 0, 2, {{0, 0, 0, ALL, family}, {2, 0, 0, ALL, proto}}}
/* mmap of a file, executable too */
#define FILEMAP(p) {p, SYS_mmap, "mmap", 0, 2, {{3, 0, 0, MAP_ANONYMOUS, 0}, {4, 1, 0, ALL, 0xffffffffu}}}
/* socket(family, type, protocol): the family and the protocol */
#define SOCKPROTO(p, family, proto) \
    {p, SYS_socket, "socket", 0, 2, {{0, 0, 0, ALL, family}, {2, 0, 0, ALL, proto}}}
/* every ioctl command of one type (the command's second byte): DRM 'd', VT 'V', KD 'K' */
#define IOCTYPE(p, t) EQ(p, ioctl, 1, 0xff00u, (uint32_t)(t) << 8)
#define SOCKOPS(p) A(p, connect), A(p, bind), A(p, listen), A(p, accept), A(p, accept4), \
    A(p, getsockname), A(p, getpeername), A(p, setsockopt), A(p, getsockopt)

static const struct rule rules[] = {
    /* allowed whatever was promised, as on OpenBSD; newer calls whose arguments seccomp cannot
     * see fail with ENOSYS, and the C library uses the older ones */
    A(P_ALWAYS, exit), A(P_ALWAYS, exit_group), A(P_ALWAYS, rt_sigreturn),
    A(P_ALWAYS, restart_syscall),
    E(P_ALWAYS, clone3, ENOSYS), E(P_ALWAYS, openat2, ENOSYS),
    /* the newer mount calls: as if the kernel had none (libglnx in Flatpak only asks) */
    E(P_ALWAYS, open_tree, ENOSYS),
    /* io_uring: never; libuv and others try it and fall back to epoll on ENOSYS */
    E(P_ALWAYS, io_uring_setup, ENOSYS),
    /* System V shared memory, semaphores and queues: never, as if the kernel had none (Qt and
     * KDE try them) */
    E(P_ALWAYS, shmget, ENOSYS), E(P_ALWAYS, semget, ENOSYS), E(P_ALWAYS, msgget, ENOSYS),
    /* narrowing further, always (OpenBSD: pledge() may always be called again): a new filter
     * or Landlock ruleset only takes away. So a program with a profile, started by a pledged
     * one, gets its own profile on top */
    EQ(P_ALWAYS, seccomp, 0, ALL, SECCOMP_SET_MODE_FILTER),
    /* libseccomp asks first what the kernel can do: answers, nothing else. It begins with a wrong
     * call of the strict mode, which has to fail with EINVAL */
    EQE(P_ALWAYS, seccomp, 0, ALL, SECCOMP_SET_MODE_STRICT, EINVAL),
    EQ(P_ALWAYS, seccomp, 0, ALL, 2 /* SECCOMP_GET_ACTION_AVAIL */),
    EQ(P_ALWAYS, seccomp, 0, ALL, 3 /* SECCOMP_GET_NOTIF_SIZES */),
    EQ(P_ALWAYS, prctl, 0, ALL, PR_SET_NO_NEW_PRIVS),
    A(P_ALWAYS, landlock_create_ruleset), A(P_ALWAYS, landlock_add_rule),
    A(P_ALWAYS, landlock_restrict_self),

    /* stdio */
    A(P_STDIO, read), A(P_STDIO, write), A(P_STDIO, readv), A(P_STDIO, writev),
    A(P_STDIO, pread64), A(P_STDIO, pwrite64), A(P_STDIO, preadv), A(P_STDIO, pwritev),
    A(P_STDIO, preadv2), A(P_STDIO, pwritev2), A(P_STDIO, close), A(P_STDIO, close_range),
    A(P_STDIO, lseek), A(P_STDIO, fstat), A(P_STDIO, fadvise64),
    /* from one open file to another */
    A(P_STDIO, copy_file_range), A(P_STDIO, sendfile), A(P_STDIO, splice), A(P_STDIO, tee),
    EQ(P_STDIO, newfstatat, 3, X_EMPTYPATH, X_EMPTYPATH),
    EQ(P_STDIO, statx, 2, X_EMPTYPATH, X_EMPTYPATH),
    /* memory: nothing executable without prot_exec, as on OpenBSD. Not even from a file: a
     * memfd is one, and so is a file the program has just written. The loader maps the
     * libraries before (P_LOADER); dlopen() later needs prot_exec */
    EQ(P_STDIO, mmap, 2, PROT_EXEC, 0),
    EQ(P_STDIO, mprotect, 2, PROT_EXEC, 0), EQ(P_STDIO, pkey_mprotect, 2, PROT_EXEC, 0),
    A(P_STDIO, munmap), A(P_STDIO, mremap), A(P_STDIO, madvise), A(P_STDIO, msync),
    A(P_STDIO, brk), A(P_STDIO, memfd_create), A(P_STDIO, membarrier),
    A(P_STDIO, rt_sigaction), A(P_STDIO, rt_sigprocmask), A(P_STDIO, rt_sigpending),
    A(P_STDIO, rt_sigsuspend), A(P_STDIO, rt_sigtimedwait), A(P_STDIO, sigaltstack),
    A(P_STDIO, pause),
    /* signals: Landlock keeps them inside the sandbox unless "proc" (raise, abort) */
    A(P_STDIO, kill), A(P_STDIO, tkill), A(P_STDIO, tgkill),
    A(P_STDIO, pipe), A(P_STDIO, pipe2), A(P_STDIO, dup), A(P_STDIO, dup2), A(P_STDIO, dup3),
    EQ(P_STDIO, socketpair, 0, ALL, 1 /* AF_UNIX */),
    A(P_STDIO, select), A(P_STDIO, pselect6), A(P_STDIO, poll), A(P_STDIO, ppoll),
    A(P_STDIO, epoll_create), A(P_STDIO, epoll_create1), A(P_STDIO, epoll_ctl),
    A(P_STDIO, epoll_wait), A(P_STDIO, epoll_pwait), A(P_STDIO, epoll_pwait2),
    A(P_STDIO, eventfd), A(P_STDIO, eventfd2), A(P_STDIO, timerfd_create),
    A(P_STDIO, timerfd_settime), A(P_STDIO, timerfd_gettime), A(P_STDIO, signalfd),
    A(P_STDIO, signalfd4),
    A(P_STDIO, nanosleep), A(P_STDIO, clock_nanosleep), A(P_STDIO, clock_gettime),
    A(P_STDIO, clock_getres), A(P_STDIO, gettimeofday), A(P_STDIO, time),
    A(P_STDIO, getitimer), A(P_STDIO, setitimer), A(P_STDIO, alarm),
    A(P_STDIO, sched_yield), A(P_STDIO, sched_getaffinity), A(P_STDIO, sched_getparam),
    A(P_STDIO, sched_getscheduler), A(P_STDIO, getcpu),
    A(P_STDIO, getpid), A(P_STDIO, getppid), A(P_STDIO, gettid), A(P_STDIO, getuid),
    A(P_STDIO, geteuid), A(P_STDIO, getgid), A(P_STDIO, getegid), A(P_STDIO, getresuid),
    A(P_STDIO, getresgid), A(P_STDIO, getgroups), A(P_STDIO, getpgrp), A(P_STDIO, getpgid),
    A(P_STDIO, getsid), A(P_STDIO, getrlimit), A(P_STDIO, getrusage), A(P_STDIO, times),
    A(P_STDIO, umask), A(P_STDIO, uname), A(P_STDIO, sysinfo),
    WIDE(P_STDIO, prlimit64, 2, 0),          /* reading limits only */
    A(P_STDIO, futex), A(P_STDIO, set_robust_list), A(P_STDIO, get_robust_list),
    A(P_STDIO, set_tid_address), A(P_STDIO, rseq), A(P_STDIO, arch_prctl),
    A(P_STDIO, getrandom),
    /* on sockets that are already open */
    A(P_STDIO, sendto), A(P_STDIO, recvfrom), A(P_STDIO, sendmsg), A(P_STDIO, recvmsg),
    A(P_STDIO, sendmmsg), A(P_STDIO, recvmmsg), A(P_STDIO, shutdown),
    A(P_STDIO, fsync), A(P_STDIO, fdatasync), A(P_STDIO, ftruncate),
    A(P_STDIO, sync_file_range), A(P_STDIO, wait4), A(P_STDIO, waitid),
    /* threads, never new namespaces */
    EQ(P_STDIO, clone, 0, X_THREAD | X_NEWNS, X_THREAD),
    EQ(P_STDIO, prctl, 0, ALL, PR_SET_NAME), EQ(P_STDIO, prctl, 0, ALL, PR_GET_NAME),
    EQ(P_STDIO, prctl, 0, ALL, PR_GET_DUMPABLE),
    /* closing itself to debuggers and core dumps (KeePassXC, ssh-agent); never opening again */
    {P_STDIO, SYS_prctl, "prctl", 0, 2, {{0, 0, 0, ALL, PR_SET_DUMPABLE}, {1, 0, 0, ALL, 0}}},
    /* the kernel's device messages (netlink uevents): nobody gets them, but libusb asks at the start of
     * programs that also work without (KeePassXC, for security keys): "not supported", not killed */
    {P_STDIO, SYS_socket, "socket", EPROTONOSUPPORT, 2, {{0, 0, 0, ALL, 16 /* AF_NETLINK */}, {2, 0, 0, ALL, 15}}},
    IOC(P_STDIO, 0x541B /* FIONREAD */), IOC(P_STDIO, 0x5421 /* FIONBIO */),
    IOC(P_STDIO, 0x5451 /* FIOCLEX */), IOC(P_STDIO, 0x5450 /* FIONCLEX */),
    IOC(P_STDIO, 0x5401 /* TCGETS */), IOC(P_STDIO, 0x5413 /* TIOCGWINSZ: isatty */),
    IOC(P_STDIO, 0x540F /* TIOCGPGRP: tcgetpgrp, read only (bash) */),
    FCN(P_STDIO, F_DUPFD), FCN(P_STDIO, F_GETFD), FCN(P_STDIO, F_SETFD), FCN(P_STDIO, F_GETFL),
    FCN(P_STDIO, F_SETFL), FCN(P_STDIO, 1030 /* F_DUPFD_CLOEXEC */),
    FCN(P_STDIO, 1032 /* F_GETPIPE_SZ */), FCN(P_STDIO, 1033 /* F_ADD_SEALS */),
    FCN(P_STDIO, 1034 /* F_GET_SEALS */),
    /* what ordinary programs do to themselves: space for an open file, POSIX timers, locked
     * and advised memory, memory policy, pidfds (signals: Landlock's scoping as for kill),
     * reading capabilities and the execution domain, priorities and I/O priority read */
    A(P_STDIO, fallocate), A(P_STDIO, readahead), A(P_STDIO, sync), A(P_STDIO, syncfs),
    A(P_STDIO, timer_create), A(P_STDIO, timer_settime), A(P_STDIO, timer_gettime),
    A(P_STDIO, timer_getoverrun), A(P_STDIO, timer_delete),
    A(P_STDIO, mlock), A(P_STDIO, mlock2), A(P_STDIO, munlock), A(P_STDIO, mlockall),
    A(P_STDIO, munlockall), A(P_STDIO, mincore), A(P_STDIO, get_mempolicy),
    A(P_STDIO, set_mempolicy), A(P_STDIO, mbind), A(P_STDIO, vmsplice),
    A(P_STDIO, pidfd_open), A(P_STDIO, pidfd_send_signal), A(P_STDIO, rt_sigqueueinfo),
    A(P_STDIO, rt_tgsigqueueinfo), A(P_STDIO, capget), A(P_STDIO, sched_getattr),
    A(P_STDIO, getpriority), A(P_STDIO, ioprio_get), A(P_STDIO, futex_waitv),
    A(P_STDIO, sched_get_priority_max), A(P_STDIO, sched_get_priority_min),
    A(P_STDIO, sched_rr_get_interval),
    EQ(P_STDIO, personality, 0, ALL, 0xffffffffu),            /* reading it only */
    EQ(P_STDIO, prctl, 0, ALL, PR_GET_PDEATHSIG), EQ(P_STDIO, prctl, 0, ALL, PR_SET_PDEATHSIG),
    EQ(P_STDIO, prctl, 0, ALL, PR_CAPBSET_READ), EQ(P_STDIO, prctl, 0, ALL, PR_GET_SECCOMP),
    EQ(P_STDIO, prctl, 0, ALL, PR_GET_NO_NEW_PRIVS), EQ(P_STDIO, prctl, 0, ALL, PR_GET_TIMERSLACK),
    EQ(P_STDIO, prctl, 0, ALL, PR_SET_TIMERSLACK), EQ(P_STDIO, prctl, 0, ALL, PR_GET_KEEPCAPS),
    EQ(P_STDIO, prctl, 0, ALL, 0x53564d41 /* PR_SET_VMA: naming its own mappings */),
    FCN(P_STDIO, 1031 /* F_SETPIPE_SZ */), FCN(P_STDIO, 8 /* F_SETOWN */),
    FCN(P_STDIO, 9 /* F_GETOWN */), FCN(P_STDIO, 10 /* F_SETSIG */), FCN(P_STDIO, 11 /* F_GETSIG */),
    FCN(P_STDIO, 15 /* F_SETOWN_EX */), FCN(P_STDIO, 16 /* F_GETOWN_EX */),
    IOC(P_STDIO, 0x5452 /* FIOASYNC */),
    /* events on files (OpenBSD: kqueue, in stdio); a watch is added by path: rpath */
    A(P_STDIO, inotify_init), A(P_STDIO, inotify_init1), A(P_STDIO, inotify_rm_watch),

    /* rpath: read-only opens, looking at files and folders */
    OPENS(P_RPATH, RDONLY_MASK, O_RDONLY),
    A(P_RPATH, stat), A(P_RPATH, lstat), A(P_RPATH, newfstatat), A(P_RPATH, statx),
    A(P_RPATH, access), A(P_RPATH, faccessat), A(P_RPATH, faccessat2), A(P_RPATH, readlink),
    A(P_RPATH, readlinkat), A(P_RPATH, getdents), A(P_RPATH, getdents64), A(P_RPATH, chdir),
    A(P_RPATH, fchdir), A(P_RPATH, getcwd), A(P_RPATH, statfs), A(P_RPATH, fstatfs),
    A(P_RPATH, getxattr), A(P_RPATH, lgetxattr), A(P_RPATH, fgetxattr), A(P_RPATH, listxattr),
    A(P_RPATH, llistxattr), A(P_RPATH, flistxattr), A(P_RPATH, inotify_add_watch),
    /* wpath: opens for writing (not creating) */
    OPENS(P_WPATH, CREATE_MASK, 0), A(P_WPATH, truncate), A(P_WPATH, getcwd),
    /* cpath: creating and removing; tmppath (dropped by OpenBSD) is the same here */
    OPENS(P_CPATH, 0, 0), A(P_CPATH, creat), A(P_CPATH, mkdir), A(P_CPATH, mkdirat),
    A(P_CPATH, rmdir), A(P_CPATH, unlink), A(P_CPATH, unlinkat), A(P_CPATH, rename),
    A(P_CPATH, renameat), A(P_CPATH, renameat2), A(P_CPATH, link), A(P_CPATH, linkat),
    A(P_CPATH, symlink), A(P_CPATH, symlinkat),
    OPENS(P_TMPPATH, 0, 0), A(P_TMPPATH, unlink), A(P_TMPPATH, unlinkat),
    A(P_DPATH, mknod), A(P_DPATH, mknodat),
    A(P_FATTR, chmod), A(P_FATTR, fchmod), A(P_FATTR, fchmodat), A(P_FATTR, fchmodat2),
    A(P_FATTR, utime), A(P_FATTR, utimes), A(P_FATTR, utimensat), A(P_FATTR, futimesat),
    A(P_CHOWN, chown), A(P_CHOWN, fchown), A(P_CHOWN, lchown), A(P_CHOWN, fchownat),
    A(P_FLOCK, flock), FCN(P_FLOCK, F_GETLK), FCN(P_FLOCK, F_SETLK), FCN(P_FLOCK, F_SETLKW),
    FCN(P_FLOCK, 36), FCN(P_FLOCK, 37), FCN(P_FLOCK, 38),       /* F_OFD_GETLK, SETLK, SETLKW */

    /* sockets */
    SOCKET(P_UNIX, 1 /* AF_UNIX */), SOCKOPS(P_UNIX),
    SOCKET(P_INET, 2 /* AF_INET */), SOCKET(P_INET, 10 /* AF_INET6 */), SOCKOPS(P_INET),
    /* dns: the resolver's sockets (plain TCP and UDP: Landlock's port rule does not cover
     * MPTCP or SCTP), and reading resolv.conf and hosts (unveil them) */
    DNSSOCK(2, 0), DNSSOCK(2, 6), DNSSOCK(2, 17), DNSSOCK(10, 0), DNSSOCK(10, 6), DNSSOCK(10, 17),
    A(P_DNS, connect), A(P_DNS, bind),
    A(P_DNS, getsockname), A(P_DNS, setsockopt), A(P_DNS, getsockopt),
    OPENS(P_DNS, RDONLY_MASK, O_RDONLY),
    /* getpw: reading passwd and group; musl's nscd socket fails quietly */
    OPENS(P_GETPW, RDONLY_MASK, O_RDONLY), EQE(P_GETPW, socket, 0, ALL, 1, EACCES),

    /* route: reading the network configuration. Netlink route sockets (ip, udhcpc's script)
     * and the interface ioctls that read. What a netlink message may change is decided by
     * the process's privileges (CAP_NET_ADMIN), not here: seccomp cannot see the message */
    SOCKPROTO(P_ROUTE, 16 /* AF_NETLINK */, 0 /* NETLINK_ROUTE */), SOCKOPS(P_ROUTE),
    /* musl's if_nametoindex() asks through a unix datagram socket */
    {P_ROUTE, SYS_socket, "socket", 0, 2, {{0, 0, 0, ALL, 1 /* AF_UNIX */}, {1, 0, 0, 0xf, 2 /* SOCK_DGRAM */}}},
    IOC(P_ROUTE, 0x8910 /* SIOCGIFNAME */), IOC(P_ROUTE, 0x8912 /* SIOCGIFCONF */),
    IOC(P_ROUTE, 0x8913 /* SIOCGIFFLAGS */), IOC(P_ROUTE, 0x8915 /* SIOCGIFADDR */),
    IOC(P_ROUTE, 0x8917 /* SIOCGIFDSTADDR */), IOC(P_ROUTE, 0x8919 /* SIOCGIFBRDADDR */),
    IOC(P_ROUTE, 0x891b /* SIOCGIFNETMASK */), IOC(P_ROUTE, 0x891d /* SIOCGIFMETRIC */),
    IOC(P_ROUTE, 0x8921 /* SIOCGIFMTU */), IOC(P_ROUTE, 0x8927 /* SIOCGIFHWADDR */),
    IOC(P_ROUTE, 0x8933 /* SIOCGIFINDEX */), IOC(P_ROUTE, 0x8942 /* SIOCGIFTXQLEN */),
    /* wroute: the interface ioctls that change */
    IOC(P_WROUTE, 0x890b /* SIOCADDRT */), IOC(P_WROUTE, 0x890c /* SIOCDELRT */),
    IOC(P_WROUTE, 0x8914 /* SIOCSIFFLAGS */), IOC(P_WROUTE, 0x8916 /* SIOCSIFADDR */),
    IOC(P_WROUTE, 0x8918 /* SIOCSIFDSTADDR */), IOC(P_WROUTE, 0x891a /* SIOCSIFBRDADDR */),
    IOC(P_WROUTE, 0x891c /* SIOCSIFNETMASK */), IOC(P_WROUTE, 0x8922 /* SIOCSIFMTU */),
    IOC(P_WROUTE, 0x8923 /* SIOCSIFNAME */), IOC(P_WROUTE, 0x8924 /* SIOCSIFHWADDR */),
    /* bpf: packet sockets (OpenBSD: /dev/bpf), e.g. a DHCP client */
    SOCKET(P_BPF, 17 /* AF_PACKET */), SOCKOPS(P_BPF),
    /* drm: the graphics card's ioctls (OpenBSD's drm promise), and the buffers and fences
     * Mesa shares with the compositor: dma-buf ('b') and sync files ('>') */
    IOCTYPE(P_DRM, 'd'), IOCTYPE(P_DRM, 'b'), IOCTYPE(P_DRM, '>'),
    /* vt: the virtual terminals and handing devices to a session (seatd): VT_* and KD*
     * ioctls, taking an input device back from a session (EVIOCREVOKE) */
    IOCTYPE(P_VT, 'V'), IOCTYPE(P_VT, 'K'), IOC(P_VT, 0x40044591 /* EVIOCREVOKE */),

    /* sandbox: building one from user namespaces, as bubblewrap does (Flatpak). Nothing else that
     * namespaces open up: no io_uring, bpf(), ptrace, perf, keyrings, userfaultfd, modules, and of
     * netlink only route (never nf_tables). The limits hold inside, too */
    A(P_SANDBOX, clone), A(P_SANDBOX, unshare), A(P_SANDBOX, mount), A(P_SANDBOX, umount2),
    /* joining the app's own (Flatpak's portal starts an app's helpers in them), and the one with the files chosen
     * for apps (packages/flatpak-portals): user, pid and mount only */
    EQ(P_SANDBOX, setns, 1, ALL, 0x10000000 /* CLONE_NEWUSER */), EQ(P_SANDBOX, setns, 1, ALL, 0x20000000 /* CLONE_NEWPID */),
    EQ(P_SANDBOX, setns, 1, ALL, 0x20000 /* CLONE_NEWNS: the kernel lets a user join only one of their own user namespaces' */),
    A(P_SANDBOX, pivot_root), A(P_SANDBOX, sethostname), A(P_SANDBOX, capset),
    EQ(P_SANDBOX, prctl, 0, ALL, 24 /* PR_CAPBSET_DROP */), EQ(P_SANDBOX, prctl, 0, ALL, 47 /* PR_CAP_AMBIENT */),
    EQ(P_SANDBOX, prctl, 0, ALL, 8 /* PR_SET_KEEPCAPS */),
    /* its parent writes its uid_map through /proc, which a closed process does not have */
    {P_SANDBOX, SYS_prctl, "prctl", 0, 2, {{0, 0, 0, ALL, PR_SET_DUMPABLE}, {1, 0, 0, ALL, 1}}},
    /* its filter for the app, set the older way */
    {P_SANDBOX, SYS_prctl, "prctl", 0, 2, {{0, 0, 0, ALL, 22 /* PR_SET_SECCOMP */}, {1, 0, 0, ALL, 2 /* filter */}}},

    /* processes */
    A(P_PROC, fork), A(P_PROC, vfork), EQ(P_PROC, clone, 0, X_NEWNS, 0),
    A(P_PROC, setsid), A(P_PROC, setpgid), A(P_PROC, setpriority), A(P_PROC, getpriority),
    A(P_PROC, sched_setaffinity), A(P_PROC, sched_setscheduler), A(P_PROC, sched_setparam),
    A(P_PROC, prlimit64), A(P_PROC, setrlimit), A(P_PROC, sched_setattr), A(P_PROC, ioprio_set),
    EQ(P_PROC, prctl, 0, ALL, PR_SET_CHILD_SUBREAPER), EQ(P_PROC, prctl, 0, ALL, PR_GET_CHILD_SUBREAPER),
    /* exec: the children's loader maps their libraries (exec runs any code anyway: a memfd) */
    A(P_EXEC, execve), A(P_EXEC, execveat), FILEMAP(P_EXEC),
    A(P_ID, setuid), A(P_ID, setgid), A(P_ID, setreuid), A(P_ID, setregid),
    A(P_ID, setresuid), A(P_ID, setresgid), A(P_ID, setgroups), A(P_ID, setfsuid),
    A(P_ID, setfsgid), A(P_ID, prlimit64), A(P_ID, setrlimit),

    /* terminals */
    IOC(P_TTY, 0x5401), IOC(P_TTY, 0x5402), IOC(P_TTY, 0x5403), IOC(P_TTY, 0x5404),
    IOC(P_TTY, 0x5409), IOC(P_TTY, 0x540A), IOC(P_TTY, 0x540B), IOC(P_TTY, 0x540F),
    IOC(P_TTY, 0x5410), IOC(P_TTY, 0x5411), IOC(P_TTY, 0x5413), IOC(P_TTY, 0x5414),
    IOC(P_TTY, 0x80045430 /* TIOCGPTN */), IOC(P_TTY, 0x40045431 /* TIOCSPTLCK */),
    IOC(P_TTY, 0x5441 /* TIOCGPTPEER */),
    /* a terminal's child taking its pty (foot, tmux, script): TIOCSCTTY, TIOCNOTTY; the
     * session id; exclusive mode; the termios2 calls */
    IOC(P_TTY, 0x540E /* TIOCSCTTY */), IOC(P_TTY, 0x5422 /* TIOCNOTTY */),
    IOC(P_TTY, 0x5429 /* TIOCGSID */), IOC(P_TTY, 0x540C /* TIOCEXCL */),
    IOC(P_TTY, 0x540D /* TIOCNXCL */), IOC(P_TTY, 0x5425 /* TCSBRKP */),
    IOC(P_TTY, 0x802c542a /* TCGETS2 */), IOC(P_TTY, 0x402c542b /* TCSETS2 */),
    IOC(P_TTY, 0x402c542c /* TCSETSW2 */), IOC(P_TTY, 0x402c542d /* TCSETSF2 */),

    A(P_PROT_EXEC, mmap), A(P_PROT_EXEC, mprotect), A(P_PROT_EXEC, pkey_mprotect),
    A(P_SETTIME, settimeofday), A(P_SETTIME, clock_settime), A(P_SETTIME, adjtimex),
    A(P_SETTIME, clock_adjtime),

    /* internal */
    OPENS(P_LOADER, RDONLY_MASK, O_RDONLY), A(P_LOADER, access), A(P_LOADER, faccessat),
    FILEMAP(P_LOADER),
    A(P_LOADER, stat), A(P_LOADER, newfstatat), A(P_LOADER, readlink),
};
#define NRULES (sizeof rules / sizeof rules[0])

void pledge_list(void)
{
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++) {
        printf("%s:", names[i].name);
        if (names[i].bit < 0) printf(" (nothing more on Linux)");
        const char *last = "";
        for (size_t r = 0; r < NRULES; r++) {
            if (rules[r].promise != names[i].bit || !strcmp(rules[r].name, last)) continue;
            printf(" %s%s", rules[r].name, rules[r].n ? "*" : "");
            last = rules[r].name;
        }
        printf("\n");
    }
    printf("(* = only with certain arguments)\n");
}

/* ---- the filter ---------------------------------------------------------------------------- */

#define MAXPROG 4096
struct prog { struct sock_filter f[MAXPROG]; int n; };

static int emit(struct prog *p, unsigned short code, unsigned char jt, unsigned char jf, uint32_t k)
{
    if (p->n >= MAXPROG) return -1;
    p->f[p->n++] = (struct sock_filter)BPF_JUMP(code, k, jt, jf);
    return p->n - 1;
}

static int jump_to(struct prog *p, int at, int target, int which)
{
    int d = target - at - 1;
    if (d < 0 || d > 255) return -1;
    if (which) p->f[at].jt = (unsigned char)d; else p->f[at].jf = (unsigned char)d;
    return 0;
}

#define ARG_LO(i) ((uint32_t)(offsetof(struct seccomp_data, args) + 8 * (i)))
#define ARG_HI(i) (ARG_LO(i) + 4)

static int active(const struct rule *r, uint64_t set)
{
    return r->promise == P_ALWAYS || (set & PBIT(r->promise));
}

static int build(struct prog *p, uint64_t set, const void *execptr, uint32_t deny)
{
    p->n = 0;
    emit(p, BPF_LD | BPF_W | BPF_ABS, 0, 0, offsetof(struct seccomp_data, arch));
    emit(p, BPF_JMP | BPF_JEQ | BPF_K, 1, 0, AUDIT_ARCH_X86_64);
    emit(p, BPF_RET | BPF_K, 0, 0, SECCOMP_RET_KILL_PROCESS);
    emit(p, BPF_LD | BPF_W | BPF_ABS, 0, 0, offsetof(struct seccomp_data, nr));
    emit(p, BPF_JMP | BPF_JSET | BPF_K, 0, 1, X_X32);
    emit(p, BPF_RET | BPF_K, 0, 0, SECCOMP_RET_KILL_PROCESS);
    /* from here on the accumulator holds the call's number: a block that loads arguments
     * ends in a return on every path, so the number is never loaded again */

    struct rule ex = {P_EXECPTR, SYS_execve, "execve", 0, 1,
                      {{0, 0, 1, 0, (uint64_t)(uintptr_t)execptr}, {0, 0, 0, 0, 0}}};
    int done[NRULES + 1];
    memset(done, 0, sizeof done);

    /* the calls allowed whatever their arguments: one jump each, to a return shared by up
     * to 200 of them (a jump reaches 255 instructions at most). Short, and quick to check:
     * the hardened JIT (bpf_jit_harden=2) costs time per instruction at every start */
    int uncond[NRULES], nu = 0;
    for (size_t i = 0; i < NRULES; i++) {
        if (!active(&rules[i], set) || rules[i].n || rules[i].err) continue;
        int seen = 0;
        for (int k = 0; k < nu; k++) if (uncond[k] == rules[i].nr) seen = 1;
        if (!seen) uncond[nu++] = rules[i].nr;
    }
    for (int c = 0; c < nu; c += 200) {
        int m = nu - c < 200 ? nu - c : 200, first = p->n;
        for (int k = 0; k < m; k++)
            if (emit(p, BPF_JMP | BPF_JEQ | BPF_K, 0, 0, (uint32_t)uncond[c + k]) < 0) return -1;
        if (emit(p, BPF_JMP | BPF_JA, 0, 0, 1) < 0) return -1;
        int ret = emit(p, BPF_RET | BPF_K, 0, 0, SECCOMP_RET_ALLOW);
        if (ret < 0) return -1;
        for (int k = 0; k < m; k++) if (jump_to(p, first + k, ret, 1) < 0) return -1;
    }
    for (size_t i = 0; i < NRULES; i++)
        for (int k = 0; k < nu; k++) if (rules[i].nr == uncond[k]) done[i] = 1;
    if (execptr) for (int k = 0; k < nu; k++) if (uncond[k] == SYS_execve) done[NRULES] = 1;

    /* the others: one block per call with every active rule's argument checks */
    for (size_t i = 0; i <= NRULES; i++) {
        const struct rule *first = i < NRULES ? &rules[i] : &ex;
        if (done[i] || (i < NRULES ? !active(first, set) : !execptr)) continue;
        int nr = first->nr;
        if (p->n > MAXPROG - 64) return -1;
        int skip = emit(p, BPF_JMP | BPF_JEQ | BPF_K, 0, 0, (uint32_t)nr);
        /* rules that compare one argument (under one mask) and allow: the argument loaded
         * once, then one jump per value to a shared return (ioctl, fcntl, prctl commands) */
        for (size_t j = i; j < NRULES; j++) {
            const struct rule *g = &rules[j];
            if (g->nr != nr || done[j] || !active(g, set) || g->n != 1 || g->err ||
                g->c[0].wide || g->c[0].ne) continue;
            unsigned char arg = g->c[0].arg;
            uint32_t mask = g->c[0].mask;
            emit(p, BPF_LD | BPF_W | BPF_ABS, 0, 0, ARG_LO(arg));
            if (mask != ALL) emit(p, BPF_ALU | BPF_AND | BPF_K, 0, 0, mask);
            int jumps[200], nj = 0;
            for (size_t k = j; k < NRULES && nj < 200; k++) {
                const struct rule *r = &rules[k];
                if (r->nr != nr || done[k] || !active(r, set) || r->n != 1 || r->err ||
                    r->c[0].wide || r->c[0].ne || r->c[0].arg != arg || r->c[0].mask != mask) continue;
                done[k] = 1;
                jumps[nj++] = emit(p, BPF_JMP | BPF_JEQ | BPF_K, 0, 0, (uint32_t)r->c[0].val);
            }
            if (emit(p, BPF_JMP | BPF_JA, 0, 0, 1) < 0) return -1;
            int ret = emit(p, BPF_RET | BPF_K, 0, 0, SECCOMP_RET_ALLOW);
            if (ret < 0) return -1;
            for (int k = 0; k < nj; k++) if (jump_to(p, jumps[k], ret, 1) < 0) return -1;
        }
        for (size_t j = i; j <= NRULES; j++) {
            const struct rule *r = j < NRULES ? &rules[j] : &ex;
            if (r->nr != nr || done[j]) continue;
            if (j < NRULES ? !active(r, set) : !execptr) continue;
            done[j] = 1;
            int fix[8], nfix = 0;
            for (int c = 0; c < r->n; c++) {
                const struct cond *k = &r->c[c];
                if (k->wide) {
                    emit(p, BPF_LD | BPF_W | BPF_ABS, 0, 0, ARG_LO(k->arg));
                    fix[nfix++] = emit(p, BPF_JMP | BPF_JEQ | BPF_K, 0, 0, (uint32_t)k->val);
                    emit(p, BPF_LD | BPF_W | BPF_ABS, 0, 0, ARG_HI(k->arg));
                    fix[nfix++] = emit(p, BPF_JMP | BPF_JEQ | BPF_K, 0, 0, (uint32_t)(k->val >> 32));
                    continue;
                }
                emit(p, BPF_LD | BPF_W | BPF_ABS, 0, 0, ARG_LO(k->arg));
                if (k->mask != ALL) emit(p, BPF_ALU | BPF_AND | BPF_K, 0, 0, k->mask);
                fix[nfix] = emit(p, BPF_JMP | BPF_JEQ | BPF_K, 0, 0, (uint32_t)k->val);
                fix[nfix] = k->ne ? -2 - fix[nfix] : fix[nfix];   /* negative: jump when equal */
                nfix++;
            }
            if (emit(p, BPF_RET | BPF_K, 0, 0,
                     r->err ? SECCOMP_RET_ERRNO | (uint32_t)r->err : SECCOMP_RET_ALLOW) < 0)
                return -1;
            for (int f = 0; f < nfix; f++) {
                int at = fix[f] < 0 ? -2 - fix[f] : fix[f];
                if (jump_to(p, at, p->n, fix[f] < 0) < 0) return -1;
            }
        }
        /* an ioctl no promise lists fails with ENOTTY ("not for this device"): it does not
         * happen, and programs probing a feature go on (pledge -d still names it) */
        uint32_t no = nr == SYS_ioctl && (deny == SECCOMP_RET_KILL_PROCESS ||
                                          deny == (SECCOMP_RET_ERRNO | ENOSYS))
                      ? SECCOMP_RET_ERRNO | ENOTTY : deny;
        if (emit(p, BPF_RET | BPF_K, 0, 0, no) < 0 || jump_to(p, skip, p->n, 0) < 0) return -1;
    }
    return emit(p, BPF_RET | BPF_K, 0, 0, deny) < 0 ? -1 : 0;
}

/* the filter's length, for pledge -V */
int pledge_filter_size(uint64_t set)
{
    static struct prog p;
    return build(&p, set, NULL, SECCOMP_RET_KILL_PROCESS) < 0 ? -1 : p.n;
}

int pledge_install(uint64_t set, const void *execptr)
{
    static struct prog p;
    uint32_t deny = set & PBIT(P_ERROR) ? SECCOMP_RET_ERRNO | ENOSYS :
                    set & PBIT(P_DEBUG) ? SECCOMP_RET_TRAP : SECCOMP_RET_KILL_PROCESS;
    if (build(&p, set, execptr, deny) < 0) {
        snprintf(errmsg, sizeof errmsg, "the filter does not fit");
        errno = E2BIG;
        return -1;
    }
    struct sock_fprog fp = {(unsigned short)p.n, p.f};
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0 ||
        syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_TSYNC, &fp) != 0) {
        snprintf(errmsg, sizeof errmsg, "seccomp: %s", strerror(errno));
        return -1;
    }
    return 0;
}

/* ---- learning ------------------------------------------------------------------------------- */

int pledge_install_learn(uint64_t set, const void *execptr, int sock)
{
    static struct prog p;
    if (build(&p, set, execptr, SECCOMP_RET_USER_NOTIF) < 0) {
        snprintf(errmsg, sizeof errmsg, "the filter does not fit");
        errno = E2BIG;
        return -1;
    }
    struct sock_fprog fp = {(unsigned short)p.n, p.f};
    int fd;
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0 ||
        (fd = (int)syscall(SYS_seccomp, SECCOMP_SET_MODE_FILTER, SECCOMP_FILTER_FLAG_NEW_LISTENER, &fp)) < 0) {
        snprintf(errmsg, sizeof errmsg, "seccomp: %s", strerror(errno));
        return -1;
    }
    /* the listener to the supervisor (sendmsg is stdio) */
    char c = 'L', cbuf[CMSG_SPACE(sizeof(int))];
    struct iovec io = {&c, 1};
    struct msghdr m = {.msg_iov = &io, .msg_iovlen = 1, .msg_control = cbuf, .msg_controllen = sizeof cbuf};
    struct cmsghdr *cm = CMSG_FIRSTHDR(&m);
    cm->cmsg_level = SOL_SOCKET;
    cm->cmsg_type = SCM_RIGHTS;
    cm->cmsg_len = CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(cm), &fd, sizeof fd);
    int ok = sendmsg(sock, &m, 0) == 1;
    close(fd);
    if (!ok) snprintf(errmsg, sizeof errmsg, "learn: no supervisor (%s)", strerror(errno));
    return ok ? 0 : -1;
}

static int cond_true(const struct cond *k, const uint64_t args[6])
{
    if (k->wide) return args[k->arg] == k->val;
    int eq = ((uint32_t)args[k->arg] & k->mask) == (uint32_t)k->val;
    return k->ne ? !eq : eq;
}

uint64_t pledge_candidates(int nr, const uint64_t args[6])
{
    uint64_t m = 0;
    for (size_t r = 0; r < NRULES; r++) {
        const struct rule *x = &rules[r];
        /* internal ones (the loader, pledge's own exec) and error have no name */
        if (x->nr != nr || x->err || !pledge_name(x->promise)) continue;
        int ok = 1;
        for (int c = 0; c < x->n && ok; c++) ok = cond_true(&x->c[c], args);
        if (ok) m |= PBIT(x->promise);
    }
    return m;
}

int pledge_loader_call(int nr, const uint64_t args[6])
{
    for (size_t r = 0; r < NRULES; r++) {
        const struct rule *x = &rules[r];
        if (x->nr != nr || x->promise != P_LOADER) continue;
        int ok = 1;
        for (int c = 0; c < x->n && ok; c++) ok = cond_true(&x->c[c], args);
        if (ok) return 1;
    }
    return 0;
}

const char *pledge_name(int bit)
{
    for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
        if (names[i].bit == bit && bit != P_ERROR) return names[i].name;
    return NULL;
}

/* ---- unveil: Landlock ---------------------------------------------------------------------- */

#define FS_FILE (LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_WRITE_FILE | \
                 LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_TRUNCATE | (UINT64_C(1) << 15))
#define FS_IOCTL_DEV (UINT64_C(1) << 15)
#define NET_BIND_TCP    (UINT64_C(1) << 0)
#define NET_CONNECT_TCP (UINT64_C(1) << 1)
#define SCOPE_UNIX   (UINT64_C(1) << 0)
#define SCOPE_SIGNAL (UINT64_C(1) << 1)

static struct uv { char *path; uint64_t access; } *uvs;
static size_t nuv;

int pledge_landlock_abi(void)
{
    return (int)syscall(SYS_landlock_create_ruleset, NULL, 0, LANDLOCK_CREATE_RULESET_VERSION);
}

int unveil(const char *path, const char *permissions)
{
    if (!path && !permissions) return unveil_commit(0, 0, 0);
    if (!path || !permissions) { errno = EINVAL; return -1; }
    uint64_t a = 0;
    for (const char *c = permissions; *c; c++) {
        switch (*c) {
        case 'r': a |= LANDLOCK_ACCESS_FS_READ_FILE | LANDLOCK_ACCESS_FS_READ_DIR | FS_IOCTL_DEV; break;
        case 'w': a |= LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_TRUNCATE | FS_IOCTL_DEV; break;
        case 'x': a |= LANDLOCK_ACCESS_FS_EXECUTE; break;
        case 'c':
            a |= LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE |
                 LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_DIR |
                 LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SOCK |
                 LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_BLOCK |
                 LANDLOCK_ACCESS_FS_MAKE_SYM | LANDLOCK_ACCESS_FS_REFER;
            break;
        default:
            snprintf(errmsg, sizeof errmsg, "unveil %s: permissions are r w x c, not %c", path, *c);
            errno = EINVAL;
            return -1;
        }
    }
    struct uv *n = realloc(uvs, (nuv + 1) * sizeof *uvs);
    if (!n) return -1;
    uvs = n;
    if (!(uvs[nuv].path = strdup(path))) return -1;
    uvs[nuv++].access = a;
    return 0;
}

static void forget(void)
{
    for (size_t i = 0; i < nuv; i++) free(uvs[i].path);
    free(uvs);
    uvs = NULL;
    nuv = 0;
}

int unveil_commit(int scope_signals, int scope_abstract_unix, int dns_only)
{
    int abi = pledge_landlock_abi();
    if (abi < 0) {
        size_t had = nuv;
        forget();
        if (!had) return 0;          /* only the scopes: nothing to keep in without Landlock */
        snprintf(errmsg, sizeof errmsg, "unveil: the kernel has no Landlock (%s)", strerror(errno));
        return -1;
    }
    uint64_t handled = 0, scoped = 0, net = 0;
    if (nuv) {
        handled = (UINT64_C(1) << 13) - 1;                /* ABI 1 */
        if (abi >= 2) handled |= LANDLOCK_ACCESS_FS_REFER;
        if (abi >= 3) handled |= LANDLOCK_ACCESS_FS_TRUNCATE;
        if (abi >= 5) handled |= FS_IOCTL_DEV;
    }
    if (abi >= 6)
        scoped = (scope_signals ? SCOPE_SIGNAL : 0) | (scope_abstract_unix ? SCOPE_UNIX : 0);
    if (abi >= 4 && dns_only) net = NET_BIND_TCP | NET_CONNECT_TCP;
    if (!handled && !scoped && !net) { forget(); return 0; }

    /* struct landlock_ruleset_attr, by hand: older headers lack .scoped */
    struct { uint64_t fs, net, scoped; } attr = {handled, net, scoped};
    size_t size = scoped ? sizeof attr : net ? 2 * sizeof attr.fs : sizeof attr.fs;
    int rs = (int)syscall(SYS_landlock_create_ruleset, &attr, size, 0);
    if (rs < 0) {
        snprintf(errmsg, sizeof errmsg, "landlock: %s", strerror(errno));
        forget();
        return -1;
    }
    for (size_t i = 0; i < nuv; i++) {
        int fd = open(uvs[i].path, O_PATH | O_CLOEXEC);
        struct stat st;
        if (fd < 0 || fstat(fd, &st) < 0) {
            snprintf(errmsg, sizeof errmsg, "unveil %s: %s", uvs[i].path, strerror(errno));
            if (fd >= 0) close(fd);
            close(rs);
            forget();
            return -1;
        }
        struct landlock_path_beneath_attr pb = {
            .allowed_access = uvs[i].access & handled & (S_ISDIR(st.st_mode) ? ~UINT64_C(0) : FS_FILE),
            .parent_fd = fd,
        };
        if (pb.allowed_access &&
            syscall(SYS_landlock_add_rule, rs, LANDLOCK_RULE_PATH_BENEATH, &pb, 0) != 0) {
            snprintf(errmsg, sizeof errmsg, "unveil %s: %s", uvs[i].path, strerror(errno));
            close(fd);
            close(rs);
            forget();
            return -1;
        }
        close(fd);
    }
    forget();
    if (net) {   /* dns without inet: TCP only to port 53 */
        struct __attribute__((packed)) { uint64_t allowed, port; } np = {NET_CONNECT_TCP, 53};
        if (syscall(SYS_landlock_add_rule, rs, 2 /* LANDLOCK_RULE_NET_PORT */, &np, 0) != 0) {
            snprintf(errmsg, sizeof errmsg, "landlock (port 53): %s", strerror(errno));
            close(rs);
            return -1;
        }
    }
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) < 0 ||
        syscall(SYS_landlock_restrict_self, rs, 0) != 0) {
        snprintf(errmsg, sizeof errmsg, "landlock: %s", strerror(errno));
        close(rs);
        return -1;
    }
    close(rs);
    return 0;
}

/* ---- OpenBSD's calls ----------------------------------------------------------------------- */

int pledge(const char *promises, const char *execpromises)
{
    uint64_t set;
    if (execpromises) {
        snprintf(errmsg, sizeof errmsg, "execpromises: not on Linux (a filter stays after exec)");
        errno = EINVAL;
        return -1;
    }
    if (!promises) return unveil_commit(0, 0, 0);
    if (pledge_parse(promises, &set) < 0) return -1;
    if (unveil_commit(!(set & PBIT(P_PROC)), !(set & PBIT(P_UNIX)),
                      (set & PBIT(P_DNS)) && !(set & PBIT(P_INET))) < 0)
        return -1;
    return pledge_install(set, NULL);
}
