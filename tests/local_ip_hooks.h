#ifndef LOCAL_IP_HOOKS_H
#define LOCAL_IP_HOOKS_H
#include <ifaddrs.h>
int local_ip_test_getifaddrs(struct ifaddrs **);
void local_ip_test_freeifaddrs(struct ifaddrs *);
#define getifaddrs local_ip_test_getifaddrs
#define freeifaddrs local_ip_test_freeifaddrs
#endif
