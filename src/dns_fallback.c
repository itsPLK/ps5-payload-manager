/* ── DNS packet helpers (host-testable) ─────────────────────── */

#include "dns_fallback.h"
#include <string.h>

#define DNS_HEADER_SIZE 12
#define DNS_TYPE_A      1
#define DNS_CLASS_IN    1

static uint16_t read_u16(const unsigned char *p) { return (uint16_t)(p[0] << 8 | p[1]); }

size_t dns_build_query(const char *host, uint16_t id, unsigned char *buf, size_t cap) {
    if (!host || !buf) return 0;
    size_t host_len = strlen(host);
    if (host_len && host[host_len - 1] == '.') host_len--;
    if (!host_len || host_len > 253) return 0;
    /* header + labels (host_len + 2 for the first length byte and the root) + type/class */
    size_t need = DNS_HEADER_SIZE + host_len + 2 + 4;
    if (need > cap) return 0;

    memset(buf, 0, DNS_HEADER_SIZE);
    buf[0] = (unsigned char)(id >> 8);
    buf[1] = (unsigned char)id;
    buf[2] = 0x01; /* RD */
    buf[5] = 1;    /* QDCOUNT */

    size_t pos = DNS_HEADER_SIZE, start = 0;
    while (start < host_len) {
        size_t end = start;
        while (end < host_len && host[end] != '.') end++;
        size_t label = end - start;
        if (!label || label > 63) return 0;
        buf[pos++] = (unsigned char)label;
        memcpy(buf + pos, host + start, label);
        pos += label;
        start = end + 1;
    }
    if (host[host_len - 1] == '.') return 0; /* "a..": empty last label */
    buf[pos++] = 0;
    buf[pos++] = 0; buf[pos++] = DNS_TYPE_A;
    buf[pos++] = 0; buf[pos++] = DNS_CLASS_IN;
    return pos;
}

/* Moves past a (possibly compressed) name. Returns the new offset, 0 on error. */
static size_t skip_name(const unsigned char *buf, size_t len, size_t pos) {
    for (int labels = 0; labels < 128; labels++) {
        if (pos >= len) return 0;
        unsigned char c = buf[pos];
        if (c == 0) return pos + 1;
        if ((c & 0xC0) == 0xC0) return pos + 2 <= len ? pos + 2 : 0;
        if (c & 0xC0) return 0;
        pos += 1 + c;
    }
    return 0;
}

int dns_parse_a_response(const unsigned char *buf, size_t len, uint16_t id, uint32_t *addr_out) {
    if (!buf || !addr_out || len < DNS_HEADER_SIZE) return -1;
    if (read_u16(buf) != id) return -1;
    if (!(buf[2] & 0x80)) return -1;      /* not a response */
    if (buf[2] & 0x02) return -1;         /* truncated */
    if ((buf[3] & 0x0F) != 0) return -1;  /* rcode */
    unsigned qdcount = read_u16(buf + 4), ancount = read_u16(buf + 6);

    size_t pos = DNS_HEADER_SIZE;
    for (unsigned i = 0; i < qdcount; i++) {
        pos = skip_name(buf, len, pos);
        if (!pos || pos + 4 > len) return -1;
        pos += 4;
    }
    for (unsigned i = 0; i < ancount; i++) {
        pos = skip_name(buf, len, pos);
        if (!pos || pos + 10 > len) return -1;
        uint16_t type = read_u16(buf + pos), klass = read_u16(buf + pos + 2);
        uint16_t rdlen = read_u16(buf + pos + 8);
        pos += 10;
        if (pos + rdlen > len) return -1;
        if (type == DNS_TYPE_A && klass == DNS_CLASS_IN && rdlen == 4) {
            memcpy(addr_out, buf + pos, 4);
            return 0;
        }
        pos += rdlen; /* CNAME and others: keep looking */
    }
    return -1;
}
