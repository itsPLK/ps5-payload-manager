/* pldmgr_get_local_ip with scripted interface lists: loopback is skipped and
 * an unconfigured 0.0.0.0 interface is "no address", not an IP. */
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "utils.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s (%s)\n", __LINE__, #x, scenario); exit(1); } } while (0)
static const char *scenario;
static struct ifaddrs nodes[4];
static struct sockaddr_in addrs[4];
static int freed;

static void script(const char *names[], const char *ips[], int count) {
    memset(nodes, 0, sizeof(nodes)); memset(addrs, 0, sizeof(addrs));
    for (int i = 0; i < count; i++) {
        addrs[i].sin_family = AF_INET; CHECK(inet_pton(AF_INET, ips[i], &addrs[i].sin_addr) == 1);
        nodes[i].ifa_name = (char *)names[i]; nodes[i].ifa_addr = (struct sockaddr *)&addrs[i];
        nodes[i].ifa_next = i + 1 < count ? &nodes[i + 1] : NULL;
    }
}
int local_ip_test_getifaddrs(struct ifaddrs **out) { *out = &nodes[0]; return 0; }
void local_ip_test_freeifaddrs(struct ifaddrs *list) { CHECK(list == &nodes[0]); freed++; }

static void expect(const char *name, const char *names[], const char *ips[], int count, const char *want) {
    scenario = name; script(names, ips, count); freed = 0;
    char ip[64] = "untouched";
    int rc = pldmgr_get_local_ip(ip, sizeof(ip));
    CHECK(freed == 1);
    if (want) { CHECK(rc == 0); CHECK(!strcmp(ip, want)); }
    else CHECK(rc == -1);
    printf("Local IP: %s passed (%s)\n", name, want ? want : "no address");
}

int main(void) {
    const char *lo[] = { "lo0" }, *lo_ip[] = { "127.0.0.1" };
    expect("loopback-only", lo, lo_ip, 1, NULL);
    const char *wake[] = { "lo0", "eth0" }, *wake_ip[] = { "127.0.0.1", "0.0.0.0" };
    expect("unconfigured", wake, wake_ip, 2, NULL);
    const char *mixed[] = { "lo0", "eth0", "wlan0" }, *mixed_ip[] = { "127.0.0.1", "0.0.0.0", "192.168.1.134" };
    expect("unconfigured-then-real", mixed, mixed_ip, 3, "192.168.1.134");
    const char *normal[] = { "eth0" }, *normal_ip[] = { "10.0.0.7" };
    expect("normal", normal, normal_ip, 1, "10.0.0.7");
    return 0;
}
