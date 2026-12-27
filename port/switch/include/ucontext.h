/* Types only: no signal frames and no context switching on the Switch. */
#ifndef NX_UCONTEXT_H
#define NX_UCONTEXT_H
#include <signal.h>
#include <stddef.h>
typedef struct { unsigned long long fault_address, regs[31], sp, pc, pstate; unsigned char __reserved[4096]; } mcontext_t;
typedef struct ucontext_s { unsigned long uc_flags; struct ucontext_s* uc_link;
                 struct { void* ss_sp; int ss_flags; size_t ss_size; } uc_stack; mcontext_t uc_mcontext; } ucontext_t;
#define PS3_SUSPEND_SIGNAL 31
static inline int  getcontext(ucontext_t* u) { (void)u; return -1; }
static inline int  swapcontext(ucontext_t* o, const ucontext_t* n) { (void)o; (void)n; return -1; }
static inline int  setcontext(const ucontext_t* n) { (void)n; return -1; }
static inline void makecontext(ucontext_t* u, void (*f)(void), int n, ...) { (void)u; (void)f; (void)n; }
#endif
