/* newlib's signal.h plus the POSIX pieces the runtime names. The Switch has no
 * signals: installing a handler fails, which every caller treats as "not
 * available". */
#ifndef NX_SIGNAL_H
#define NX_SIGNAL_H
#include_next <signal.h>
#include <stdint.h>
#ifndef SA_SIGINFO
#define SA_SIGINFO 4
#endif
#define SA_ONSTACK 0x08000000
#define SA_RESTART 0x10000000
#define SA_NODEFER 0x40000000
#ifndef BUS_ADRALN
#define BUS_ADRALN 1
#define BUS_OBJERR 3
#define ILL_PRVOPC 5
#define ILL_PRVREG 6
#define FPE_INTDIV 1
#define FPE_INTOVF 2
#define FPE_FLTDIV 3
#define FPE_FLTOVF 4
#define FPE_FLTUND 5
#define FPE_FLTRES 6
#define FPE_FLTINV 7
#define FPE_FLTSUB 8
#endif
typedef struct { int si_signo, si_errno, si_code; void* si_addr; } nx_siginfo_t;
struct nx_sigaction { union { void (*sa_handler)(int); void (*sa_sigaction)(int, nx_siginfo_t*, void*); };
                      sigset_t sa_mask; int sa_flags; };
static inline int nx_sigaction(int s, const struct nx_sigaction* a, struct nx_sigaction* o)
{ (void)s; (void)a; (void)o; return -1; }
#undef sa_handler
#undef sa_sigaction
#define siginfo_t nx_siginfo_t
#define sigaction nx_sigaction
#endif
