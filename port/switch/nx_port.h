#ifndef NX_PORT_H
#define NX_PORT_H
#include <stdint.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
void  nx_boot(int* argc, char*** argv);
void* nx_vm_reserve(uint64_t size);             /* the 4 GB aligned guest window */
int   nx_vm_commit(uintptr_t addr, size_t len); /* 1 = all of it is backed */
int   nx_vm_owns(uintptr_t addr);
void  nx_vm_stats(void);
int   nx_app_running(void);
int   nx_house_start(const char* log);          /* the log, the CPU clock, the hang watch (nx_house.c) */
void  nx_house_run(void);
void  nx_log_sync(void);
void  nx_log_say(const char* l);                /* past stdio and its locks */
void  nx_log_card(void);                        /* all of the log onto the card */
extern volatile int nx_log_safe;
void  nx_house_stop(void);
int   nx_exitspawn(const char* path, const char* args);
int   nx_can_restart(void);                     /* 1: the installed title, which the system starts again by itself */
void  nx_test_keep_log(void);                   /* the test menu and the self-running test (nx_test.c) */
int   nx_test_menu(int waiting);
void  nx_test_start(void);
void  nx_check_memory(void);
void  nx_threads_where(void (*say)(const char* line));
extern volatile unsigned g_nx_frames;
#ifdef __cplusplus
}
#endif
#endif
