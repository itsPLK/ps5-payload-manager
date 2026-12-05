/* ── DNS fallback for failed system lookups (see dns_fallback.h) ── */

#include "dns_fallback.h"
#include "pldmgr.h"
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

extern int sceNetCtlGetInfo(int code, void *info);

#define NET_CTL_INFO_PRIMARY_DNS   17
#define NET_CTL_INFO_SECONDARY_DNS 18
#define NET_CTL_INFO_BUFFER_SIZE   256
#define DNS_FALLBACK_TIMEOUT_SEC   2

int __real_getaddrinfo(const char *, const char *, const struct addrinfo *, struct addrinfo **);

/* Reads a DNS server address from the console's network settings. */
static int configured_dns_server(int code, struct in_addr *out) {
    char info[NET_CTL_INFO_BUFFER_SIZE] = {0};
    if (sceNetCtlGetInfo(code, info) != 0) return -1;
    info[sizeof(info) - 1] = '\0';
    if (!inet_aton(info, out) || out->s_addr == INADDR_ANY) return -1;
    return 0;
}

static int query_server(const char *host, struct in_addr server, uint32_t *addr_out) {
    static unsigned counter;
    uint16_t id = (uint16_t)((unsigned)time(NULL) * 2654435761u ^ (uintptr_t)&id ^ ++counter);
    unsigned char packet[DNS_FALLBACK_MAX_PACKET];
    size_t len = dns_build_query(host, id, packet, sizeof(packet));
    if (!len) return -1;

    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct timeval timeout = { DNS_FALLBACK_TIMEOUT_SEC, 0 };
    struct sockaddr_in addr = { 0 };
    addr.sin_family = AF_INET;
    addr.sin_port = htons(53);
    addr.sin_addr = server;
    int rc = -1;
    if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 &&
        connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 &&
        send(fd, packet, len, 0) == (ssize_t)len) {
        /* Skip stray replies (other ids) until the timeout. */
        for (int tries = 0; tries < 4 && rc != 0; tries++) {
            ssize_t got = recv(fd, packet, sizeof(packet), 0);
            if (got <= 0) break;
            rc = dns_parse_a_response(packet, (size_t)got, id, addr_out);
        }
    }
    close(fd);
    return rc;
}

static int direct_lookup(const char *host, char *ip, size_t ip_size) {
    static const int codes[] = { NET_CTL_INFO_PRIMARY_DNS, NET_CTL_INFO_SECONDARY_DNS };
    static int logged;
    for (size_t i = 0; i < sizeof(codes) / sizeof(codes[0]); i++) {
        struct in_addr server;
        uint32_t found;
        if (configured_dns_server(codes[i], &server) != 0) continue;
        if (query_server(host, server, &found) != 0) continue;
        if (!inet_ntop(AF_INET, &found, ip, (socklen_t)ip_size)) return -1;
        if (!logged) {
            logged = 1;
            char server_ip[INET_ADDRSTRLEN] = "?";
            inet_ntop(AF_INET, &server, server_ip, sizeof(server_ip));
            pldmgr_log("[PLDMGR] System DNS lookup failed for %s; resolved it by asking %s directly.\n",
                       host, server_ip);
        }
        return 0;
    }
    return -1;
}

int __wrap_getaddrinfo(const char *node, const char *service,
                       const struct addrinfo *hints, struct addrinfo **res) {
    int rc = __real_getaddrinfo(node, service, hints, res);
    if (rc != EAI_FAIL || !node || (hints && (hints->ai_flags & AI_NUMERICHOST))) return rc;
    struct in_addr numeric;
    if (inet_aton(node, &numeric)) return rc;

    char ip[INET_ADDRSTRLEN];
    if (direct_lookup(node, ip, sizeof(ip)) != 0) return rc;
    struct addrinfo numeric_hints = { 0 };
    if (hints) {
        numeric_hints.ai_flags = hints->ai_flags;
        numeric_hints.ai_family = hints->ai_family;
        numeric_hints.ai_socktype = hints->ai_socktype;
        numeric_hints.ai_protocol = hints->ai_protocol;
    }
    numeric_hints.ai_flags |= AI_NUMERICHOST;
    return __real_getaddrinfo(ip, service, &numeric_hints, res);
}
