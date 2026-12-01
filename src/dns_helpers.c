/* ── DNS cache helpers ─────────────────────────────────────── */

#include "dns_helpers.h"
#include "pldmgr.h"
#include <arpa/inet.h>

/* Provided by libSceNet (already linked for the main ELF). Signatures follow
 * SharpProspero's libSceNet interop: the flush needs the DNS subsystem
 * configured first, otherwise every flags value is rejected with
 * SCE_HTTP_ERROR_PARSE_HTTP_INVALID_VALUE. */
extern int sceNetInit(void);
extern int sceNetCtlGetInfo(int, void *);
extern int sceNetSetDnsInfo(const void *, int);
extern int sceNetClearDnsCache(int);

/* SCE_NET_CTL_INFO_* codes and GetInfo buffer size (SharpProspero NetCtl.cs). */
#define SCE_NET_CTL_INFO_PRIMARY_DNS   17
#define SCE_NET_CTL_INFO_SECONDARY_DNS 18
#define SCE_NET_CTL_INFO_DEFAULT_ROUTE 16
#define SCE_NET_CTL_INFO_SIZE          256

/* DNS fallback pair as libnet expects it (two addresses, network byte order). */
struct dns_cache_net_info { unsigned int primary; unsigned int secondary; };

int dns_helpers_clear_dns_cache(void) {
    /* The PS5 resolver (sceNetResolver*) caches DNS state in the kernel, and
     * one failed lookup (e.g. SERVFAIL from a slow upstream) makes every
     * later lookup fail forever. Re-apply the console's currently configured
     * DNS servers first — never invent one, most users do not run a local
     * interceptor such as nanoDNS — then flush so the next request can
     * resolve hostnames again. NetCtl reports the servers as NUL-terminated
     * dotted-IP strings, empty when none is configured; the default-route
     * gateway (code 16) is the auto-DNS server NetCtl itself uses.
     * Returns the sceNetClearDnsCache code (0 = flushed); logs the details. */
    sceNetInit();
    char dns1[SCE_NET_CTL_INFO_SIZE] = {0}, dns2[SCE_NET_CTL_INFO_SIZE] = {0};
    sceNetCtlGetInfo(SCE_NET_CTL_INFO_PRIMARY_DNS, dns1);
    sceNetCtlGetInfo(SCE_NET_CTL_INFO_SECONDARY_DNS, dns2);
    if (!dns1[0])
        sceNetCtlGetInfo(SCE_NET_CTL_INFO_DEFAULT_ROUTE, dns1);
    int set_res = -1, dns_res;
    unsigned int srv1 = dns1[0] ? inet_addr(dns1) : 0u;
    unsigned int srv2 = dns2[0] ? inet_addr(dns2) : 0u;
    if (srv1 == 0xFFFFFFFFu) srv1 = 0u; /* unparseable: treat as unset */
    if (srv2 == 0xFFFFFFFFu) srv2 = 0u;
    if (srv1 || srv2) {
        struct dns_cache_net_info dns_info = { srv1, srv2 };
        set_res = sceNetSetDnsInfo(&dns_info, 0);
    }
    dns_res = sceNetClearDnsCache(0);
    pldmgr_log("[PLDMGR] DNS cache cleared because we could not resolve hostname (configured dns: \"%s\", \"%s\", setDnsInfo returned 0x%08x, sceNetClearDnsCache returned 0x%08x)\n",
               dns1, dns2, (unsigned)set_res, (unsigned)dns_res);
    return dns_res;
}
