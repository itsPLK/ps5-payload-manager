#ifndef DNS_HELPERS_H
#define DNS_HELPERS_H

/* Clear libnet's DNS cache so a poisoned failed lookup stops blocking every
 * later request; re-applies the console's configured DNS servers first.
 * Returns the sceNetClearDnsCache code (0 = flushed). */
int dns_helpers_clear_dns_cache(void);

#endif
