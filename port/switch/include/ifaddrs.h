#ifndef NX_IFADDRS_H
#define NX_IFADDRS_H
#include <sys/socket.h>
struct ifaddrs { struct ifaddrs* ifa_next; char* ifa_name; unsigned ifa_flags;
                 struct sockaddr* ifa_addr; struct sockaddr* ifa_netmask; };
static inline int  getifaddrs(struct ifaddrs** o) { *o = 0; return -1; }
static inline void freeifaddrs(struct ifaddrs* i) { (void)i; }
#endif
