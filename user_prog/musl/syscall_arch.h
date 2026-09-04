/* NovaT_OS musl port: arch/x86_64/syscall_arch.h replacement.
 *
 * Drop-in replacement for musl's arch/x86_64/syscall_arch.h.
 * musl upstream emits Linux x86_64 ABI (num=%rax, args %rdi,%rsi,%rdx,
 * %r10,%r8,%r9). NovaT_OS uses a shifted ABI (num=%rax, args
 * %rsi,%rdx,%r10,%r8,%r9) with NovaT-native syscall numbers, so stock
 * musl binaries trap into the wrong handler. This header emits the
 * NovaT layout and maps Linux __NR_* to NovaT SYS_* (see novatos-nr.h).
 *
 * Install: copy over musl-*/arch/x86_64/syscall_arch.h before running
 * musl's ./configure, or pass --with-arch override in build-musl.sh.
 */

#ifndef _NOVATOS_SYSCALL_ARCH_H
#define _NOVATOS_SYSCALL_ARCH_H

/* NovaT native numbers (must match kernel/arch/x86_64/syscall.h) */
#define NOVAT_SYS_EXIT       0
#define NOVAT_SYS_WRITE      1
#define NOVAT_SYS_READ       2
#define NOVAT_SYS_GETPID     3
#define NOVAT_SYS_YIELD      4
#define NOVAT_SYS_OPEN       5
#define NOVAT_SYS_CLOSE      6
#define NOVAT_SYS_STAT       7
#define NOVAT_SYS_UNLINK     8
#define NOVAT_SYS_EXEC       9
#define NOVAT_SYS_FORK       11
#define NOVAT_SYS_WAIT       12
#define NOVAT_SYS_KILL       13
#define NOVAT_SYS_SIGNAL     14
#define NOVAT_SYS_PIPE       15
#define NOVAT_SYS_MMAP       16
#define NOVAT_SYS_MUNMAP     17
#define NOVAT_SYS_MPROTECT   23
#define NOVAT_SYS_BRK        34
#define NOVAT_SYS_ARCH_PRCTL 35
#define NOVAT_SYS_OPENAT     36
#define NOVAT_SYS_LSEEK      37
#define NOVAT_SYS_FSTAT      38
#define NOVAT_SYS_EXIT_GROUP 39
#define NOVAT_SYS_SET_TID_ADDRESS 40
#define NOVAT_SYS_CLOCK_GETTIME 41
#define NOVAT_SYS_NANOSLEEP  42
#define NOVAT_SYS_RT_SIGACTION 43
#define NOVAT_SYS_RT_SIGPROCMASK 44
#define NOVAT_SYS_IOCTL      45
#define NOVAT_SYS_ACCESS     46
#define NOVAT_SYS_DUP        47
#define NOVAT_SYS_DUP2       48
#define NOVAT_SYS_FUTEX      49
#define NOVAT_SYS_UNAME      50
#define NOVAT_SYS_READV      51
#define NOVAT_SYS_WRITEV     52
#define NOVAT_SYS_GETUID     53
#define NOVAT_SYS_GETGID     54
#define NOVAT_SYS_MADVISE    57
#define NOVAT_SYS_SIGALTSTACK 58
#define NOVAT_SYS_GETTID     59

/* Map the Linux numbers musl actually emits for a static hello to
 * NovaT numbers. Full mapping lives in the build script's sed step;
 * the hot path (write/exit_group/mmap/mprotect/brk/arch_prctl/
 * set_tid_address) is translated here so a hand-rolled musl asm
 * still works if the sed step is skipped. */
static inline long __novatos_map_nr(long n)
{
	switch (n) {
	case 0:   return NOVAT_SYS_READ;      /* __NR_read */
	case 1:   return NOVAT_SYS_WRITE;     /* __NR_write */
	case 3:   return NOVAT_SYS_CLOSE;     /* __NR_close */
	case 4:   return NOVAT_SYS_FSTAT;     /* __NR_stat -> fstat-ish */
	case 5:   return NOVAT_SYS_FSTAT;     /* __NR_fstat */
	case 8:   return NOVAT_SYS_LSEEK;     /* __NR_lseek */
	case 9:   return NOVAT_SYS_MMAP;      /* __NR_mmap */
	case 10:  return NOVAT_SYS_MPROTECT;  /* __NR_mprotect */
	case 11:  return NOVAT_SYS_MUNMAP;    /* __NR_munmap */
	case 12:  return NOVAT_SYS_BRK;       /* __NR_brk */
	case 16:  return NOVAT_SYS_IOCTL;     /* __NR_ioctl */
	case 20:  return NOVAT_SYS_WRITEV;    /* __NR_writev */
	case 21:  return NOVAT_SYS_ACCESS;    /* __NR_access */
	case 32:  return NOVAT_SYS_DUP;       /* __NR_dup */
	case 33:  return NOVAT_SYS_DUP2;      /* __NR_dup2 */
	case 35:  return NOVAT_SYS_NANOSLEEP; /* __NR_nanosleep */
	case 39:  return NOVAT_SYS_GETPID;    /* __NR_getpid */
	case 57:  return NOVAT_SYS_FORK;      /* __NR_fork */
	case 59:  return NOVAT_SYS_EXEC;      /* __NR_execve (argv path) */
	case 60:  return NOVAT_SYS_EXIT;      /* __NR_exit */
	case 62:  return NOVAT_SYS_KILL;      /* __NR_kill */
	case 63:  return NOVAT_SYS_UNAME;     /* __NR_uname */
	case 102: return NOVAT_SYS_GETUID;    /* __NR_getuid */
	case 104: return NOVAT_SYS_GETGID;    /* __NR_getgid */
	case 157: return NOVAT_SYS_ARCH_PRCTL;/* __NR_arch_prctl */
	case 158: return NOVAT_SYS_ARCH_PRCTL;/* alias used by some toolchains */
	case 186: return NOVAT_SYS_GETTID;    /* __NR_gettid */
	case 202: return NOVAT_SYS_FUTEX;     /* __NR_futex */
	case 218: return NOVAT_SYS_SET_TID_ADDRESS; /* __NR_set_tid_address */
	case 228: return NOVAT_SYS_CLOCK_GETTIME;   /* __NR_clock_gettime */
	case 231: return NOVAT_SYS_EXIT_GROUP;      /* __NR_exit_group */
	case 257: return NOVAT_SYS_OPENAT;    /* __NR_openat */
	case 262: return NOVAT_SYS_FSTAT;     /* __NR_newfstatat -> fstat */
	case 268: return NOVAT_SYS_RT_SIGACTION;  /* __NR_rt_sigaction */
	case 269: return NOVAT_SYS_RT_SIGPROCMASK;/* __NR_rt_sigprocmask */
	case 28:  return NOVAT_SYS_MADVISE;   /* __NR_madvise */
	case 131: return NOVAT_SYS_SIGALTSTACK; /* __NR_sigaltstack */
	default:  return n; /* unknown: trap so kernel logs it */
	}
}

/* Emit NovaT layout: num in %rax, args in %rsi,%rdx,%r10,%r8,%r9. */
#define __novatos_syscall0(n) ({ \
	long __r; \
	register long __n __asm__("rax") = __novatos_map_nr(n); \
	__asm__ __volatile__("syscall" : "=a"(__r) : "r"(__n) \
		: "rcx", "r11", "memory"); \
	__r; })

#define __novatos_syscall1(n, a1) ({ \
	long __r; \
	register long __n __asm__("rax") = __novatos_map_nr(n); \
	register long __a1 __asm__("rsi") = (long)(a1); \
	__asm__ __volatile__("syscall" : "=a"(__r) : "r"(__n), "r"(__a1) \
		: "rcx", "r11", "memory"); \
	__r; })

#define __novatos_syscall2(n, a1, a2) ({ \
	long __r; \
	register long __n __asm__("rax") = __novatos_map_nr(n); \
	register long __a1 __asm__("rsi") = (long)(a1); \
	register long __a2 __asm__("rdx") = (long)(a2); \
	__asm__ __volatile__("syscall" : "=a"(__r) : "r"(__n), "r"(__a1), "r"(__a2) \
		: "rcx", "r11", "memory"); \
	__r; })

#define __novatos_syscall3(n, a1, a2, a3) ({ \
	long __r; \
	register long __n __asm__("rax") = __novatos_map_nr(n); \
	register long __a1 __asm__("rsi") = (long)(a1); \
	register long __a2 __asm__("rdx") = (long)(a2); \
	register long __a3 __asm__("r10") = (long)(a3); \
	__asm__ __volatile__("syscall" : "=a"(__r) \
		: "r"(__n), "r"(__a1), "r"(__a2), "r"(__a3) \
		: "rcx", "r11", "memory"); \
	__r; })

#define __novatos_syscall4(n, a1, a2, a3, a4) ({ \
	long __r; \
	register long __n __asm__("rax") = __novatos_map_nr(n); \
	register long __a1 __asm__("rsi") = (long)(a1); \
	register long __a2 __asm__("rdx") = (long)(a2); \
	register long __a3 __asm__("r10") = (long)(a3); \
	register long __a4 __asm__("r8") = (long)(a4); \
	__asm__ __volatile__("syscall" : "=a"(__r) \
		: "r"(__n), "r"(__a1), "r"(__a2), "r"(__a3), "r"(__a4) \
		: "rcx", "r11", "memory"); \
	__r; })

#define __novatos_syscall5(n, a1, a2, a3, a4, a5) ({ \
	long __r; \
	register long __n __asm__("rax") = __novatos_map_nr(n); \
	register long __a1 __asm__("rsi") = (long)(a1); \
	register long __a2 __asm__("rdx") = (long)(a2); \
	register long __a3 __asm__("r10") = (long)(a3); \
	register long __a4 __asm__("r8") = (long)(a4); \
	register long __a5 __asm__("r9") = (long)(a5); \
	__asm__ __volatile__("syscall" : "=a"(__r) \
		: "r"(__n), "r"(__a1), "r"(__a2), "r"(__a3), "r"(__a4), "r"(__a5) \
		: "rcx", "r11", "memory"); \
	__r; })

/* musl entry points: redirect to NovaT layout. mmap needs 6 args on
 * Linux; NovaT phase 1 only supports anonymous mappings (fd/offset
 * ignored), so fold it into the 5-arg form. */
static inline long __syscall0(long n) { return __novatos_syscall0(n); }
static inline long __syscall1(long n, long a1) { return __novatos_syscall1(n, a1); }
static inline long __syscall2(long n, long a1, long a2) { return __novatos_syscall2(n, a1, a2); }
static inline long __syscall3(long n, long a1, long a2, long a3) { return __novatos_syscall3(n, a1, a2, a3); }
static inline long __syscall4(long n, long a1, long a2, long a3, long a4) { return __novatos_syscall4(n, a1, a2, a3, a4); }
static inline long __syscall5(long n, long a1, long a2, long a3, long a4, long a5) { return __novatos_syscall5(n, a1, a2, a3, a4, a5); }
static inline long __syscall6(long n, long a1, long a2, long a3, long a4, long a5, long a6)
{
	(void)a6; /* fd/offset ignored: MAP_ANONYMOUS only in phase 1 */
	return __novatos_syscall5(n, a1, a2, a3, a4, a5);
}

#define __SYSCALL_LL_E 0
#define __SYSCALL_LL_O 0

#endif /* _NOVATOS_SYSCALL_ARCH_H */
