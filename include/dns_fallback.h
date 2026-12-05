#ifndef DNS_FALLBACK_H
#define DNS_FALLBACK_H

#include <stddef.h>
#include <stdint.h>

/* Minimal DNS client used when the system resolver fails.
 *
 * On the PS5, after one failed lookup the resolver of a process moves to the
 * secondary DNS server and stays there. When the secondary is unusable (for
 * example 127.0.0.2, which does not exist on the console's loopback), every
 * later lookup in that process fails at once and nothing is sent, even after
 * the primary server works again. getaddrinfo is wrapped at link time
 * (-Wl,--wrap=getaddrinfo) so that a failed lookup is retried by asking the
 * configured DNS servers directly. */

#define DNS_FALLBACK_MAX_PACKET 512

/* Builds an A/IN query for host into buf. Returns the length, 0 on error. */
size_t dns_build_query(const char *host, uint16_t id, unsigned char *buf, size_t cap);

/* Finds the first A record answering a query with this id.
 * Writes the address in network byte order. Returns 0 when one is found. */
int dns_parse_a_response(const unsigned char *buf, size_t len, uint16_t id, uint32_t *addr_out);

#endif
