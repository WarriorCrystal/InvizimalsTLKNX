/* Force-included in every Switch translation unit: small gaps in newlib. */
#ifndef NX_PRELUDE_H
#define NX_PRELUDE_H
#ifndef __ASSEMBLER__
#include <time.h>
#include <pthread.h>
#include <setjmp.h>
#include <limits.h>
#ifndef PTHREAD_STACK_MIN
#define PTHREAD_STACK_MIN 0x4000
#endif
#ifdef __cplusplus
extern "C" {
#endif
time_t timegm(struct tm* t);
int pthread_mutex_timedlock(pthread_mutex_t* m, const struct timespec* abs);
#ifndef _setjmp
#define _setjmp setjmp
#define _longjmp longjmp
#endif
#ifdef __cplusplus
}
#endif
#endif
#endif
