#ifndef NX_SYS_SYSCALL_H
#define NX_SYS_SYSCALL_H
#ifdef __cplusplus
extern "C" {
#endif
#define SYS_gettid 178
long syscall(long n, ...);
#ifdef __cplusplus
}
#endif
#endif
