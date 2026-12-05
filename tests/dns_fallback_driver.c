/* Host tests for src/dns_fallback.c (DNS query builder and A-record parser). */

#include "dns_fallback.h"
#include <arpa/inet.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(cond) do { if (!(cond)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static const unsigned char question[] = {
    6, 'i', 't', 's', 'p', 'l', 'k', 6, 'g', 'i', 't', 'h', 'u', 'b', 2, 'i', 'o', 0, 0, 1, 0, 1 };

/* Response header for id 0x1234 with the given flags/counts, then the question. */
static size_t response(unsigned char *buf, unsigned char flags2, unsigned char flags3, int ancount) {
    unsigned char header[12] = { 0x12, 0x34, flags2, flags3, 0, 1, 0, (unsigned char)ancount, 0, 0, 0, 0 };
    memcpy(buf, header, sizeof(header));
    memcpy(buf + 12, question, sizeof(question));
    return 12 + sizeof(question);
}

static size_t add_record(unsigned char *buf, size_t pos, int type, const unsigned char *rdata, int rdlen) {
    const unsigned char rr[] = { 0xC0, 12, 0, (unsigned char)type, 0, 1, 0, 0, 0x0E, 0x10, 0, (unsigned char)rdlen };
    memcpy(buf + pos, rr, sizeof(rr));
    memcpy(buf + pos + sizeof(rr), rdata, (size_t)rdlen);
    return pos + sizeof(rr) + (size_t)rdlen;
}

static void test_build_query(void) {
    unsigned char buf[DNS_FALLBACK_MAX_PACKET];
    size_t len = dns_build_query("itsplk.github.io", 0x1234, buf, sizeof(buf));
    CHECK(len == 12 + sizeof(question));
    CHECK(buf[0] == 0x12 && buf[1] == 0x34 && buf[2] == 0x01 && buf[5] == 1);
    CHECK(memcmp(buf + 12, question, sizeof(question)) == 0);
    CHECK(dns_build_query("itsplk.github.io.", 0x1234, buf, sizeof(buf)) == len);

    CHECK(dns_build_query("", 1, buf, sizeof(buf)) == 0);
    CHECK(dns_build_query(".", 1, buf, sizeof(buf)) == 0);
    CHECK(dns_build_query("a..b", 1, buf, sizeof(buf)) == 0);
    CHECK(dns_build_query(".a", 1, buf, sizeof(buf)) == 0);
    CHECK(dns_build_query("a..", 1, buf, sizeof(buf)) == 0);
    CHECK(dns_build_query(NULL, 1, buf, sizeof(buf)) == 0);
    CHECK(dns_build_query("itsplk.github.io", 1, buf, len - 1) == 0);

    char label[80];
    memset(label, 'a', 64); strcpy(label + 64, ".io");
    CHECK(dns_build_query(label, 1, buf, sizeof(buf)) == 0);
    label[63] = '\0';
    CHECK(dns_build_query(label, 1, buf, sizeof(buf)) != 0);
}

static void test_parse(void) {
    unsigned char buf[DNS_FALLBACK_MAX_PACKET];
    const unsigned char ip[4] = { 185, 199, 108, 153 };
    uint32_t addr = 0;

    size_t len = add_record(buf, response(buf, 0x81, 0x80, 1), 1, ip, 4);
    CHECK(dns_parse_a_response(buf, len, 0x1234, &addr) == 0);
    CHECK(memcmp(&addr, ip, 4) == 0);
    CHECK(dns_parse_a_response(buf, len, 0x4321, &addr) != 0);      /* other id */
    for (size_t cut = 0; cut < len; cut++)                            /* every truncation */
        CHECK(dns_parse_a_response(buf, cut, 0x1234, &addr) != 0);

    /* CNAME first, then the A record. */
    const unsigned char cname[] = { 3, 'w', 'w', 'w', 0xC0, 12 };
    len = add_record(buf, response(buf, 0x81, 0x80, 2), 5, cname, sizeof(cname));
    len = add_record(buf, len, 1, ip, 4);
    addr = 0;
    CHECK(dns_parse_a_response(buf, len, 0x1234, &addr) == 0 && memcmp(&addr, ip, 4) == 0);

    len = add_record(buf, response(buf, 0x81, 0x82, 1), 1, ip, 4);    /* SERVFAIL */
    CHECK(dns_parse_a_response(buf, len, 0x1234, &addr) != 0);
    len = add_record(buf, response(buf, 0x01, 0x80, 1), 1, ip, 4);    /* a query, not a response */
    CHECK(dns_parse_a_response(buf, len, 0x1234, &addr) != 0);
    len = add_record(buf, response(buf, 0x83, 0x80, 1), 1, ip, 4);    /* truncated (TC) */
    CHECK(dns_parse_a_response(buf, len, 0x1234, &addr) != 0);
    len = response(buf, 0x81, 0x80, 0);                                /* no answers */
    CHECK(dns_parse_a_response(buf, len, 0x1234, &addr) != 0);
    len = add_record(buf, response(buf, 0x81, 0x80, 1), 28, ip, 4);   /* AAAA-typed */
    CHECK(dns_parse_a_response(buf, len, 0x1234, &addr) != 0);

    /* Compression pointer loop in the question name must not hang. */
    len = response(buf, 0x81, 0x80, 1);
    buf[12] = 0xC0; buf[13] = 12;
    CHECK(dns_parse_a_response(buf, len, 0x1234, &addr) != 0);

    /* Random bytes with a matching header must never read out of bounds. */
    srand(1);
    for (int round = 0; round < 20000; round++) {
        size_t n = 12 + (size_t)(rand() % 120);
        unsigned char *junk = malloc(n);
        for (size_t i = 0; i < n; i++) junk[i] = (unsigned char)rand();
        junk[0] = 0x12; junk[1] = 0x34; junk[2] |= 0x80; junk[2] &= ~0x02; junk[3] &= 0xF0;
        dns_parse_a_response(junk, n, 0x1234, &addr);
        free(junk);
    }
}

int main(void) {
    test_build_query();
    test_parse();
    if (failures) return 1;
    puts("DNS fallback: query builder and response parser pass");
    return 0;
}
