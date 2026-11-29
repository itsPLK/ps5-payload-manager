#include "update_rules.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/* See update_rules.h: every branch below mirrors versions.js. */

static int is_digit(char c) { return c >= '0' && c <= '9'; }
static int is_letter(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
static int present(const char *s) { return s && s[0]; }
/* JS String.prototype.trim() whitespace, ASCII subset. */
static int is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }

typedef struct { const char *start; size_t len; int digit; } Token;

/* Next token after *p, skipping separators. Returns 0 when none is left. */
static int next_token(const char **p, const char *end, Token *t) {
    const char *s = *p;
    while (s < end && !is_digit(*s) && !is_letter(*s)) s++;
    if (s >= end) { *p = s; return 0; }
    t->start = s;
    t->digit = is_digit(*s);
    while (s < end && (t->digit ? is_digit(*s) : is_letter(*s))) s++;
    t->len = (size_t)(s - t->start);
    *p = s;
    return 1;
}

/* tokenizeVersion's input: trim, drop one leading v/V, trim again. */
static void version_bounds(const char *v, const char **start, const char **end) {
    const char *s = v, *e = v + strlen(v);
    while (s < e && is_space(*s)) s++;
    while (e > s && is_space(e[-1])) e--;
    if (s < e && (*s == 'v' || *s == 'V')) {
        s++;
        while (s < e && is_space(*s)) s++;
    }
    *start = s; *end = e;
}

static int has_tokens(const char *start, const char *end) {
    Token t; return next_token(&start, end, &t);
}

/* Date.parse for the formats catalogs use: YYYY-MM-DD, optionally followed by
 * THH:MM[:SS] and Z. A date alone is UTC in JS; date-time without Z is local
 * time in JS, and timegm/mktime follow the same split. */
static int parse_date(const char *s, time_t *out) {
    int y, mo, d, h = 0, mi = 0, sec = 0, n = 0;
    if (sscanf(s, "%4d-%2d-%2d%n", &y, &mo, &d, &n) != 3 || n != 10) return -1;
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return -1;
    const char *rest = s + n;
    int utc = 1;
    if (*rest == 'T') {
        int m = 0;
        if (sscanf(rest, "T%2d:%2d%n", &h, &mi, &m) != 2 || m != 6) return -1;
        rest += m;
        if (*rest == ':') {
            int k = 0;
            if (sscanf(rest, ":%2d%n", &sec, &k) != 1 || k != 3) return -1;
            rest += k;
        }
        if (*rest == 'Z') rest++; else utc = 0;
        if (h > 23 || mi > 59 || sec > 59) return -1;
    }
    if (*rest) return -1;
    struct tm tm = {0};
    tm.tm_year = y - 1900; tm.tm_mon = mo - 1; tm.tm_mday = d;
    tm.tm_hour = h; tm.tm_min = mi; tm.tm_sec = sec; tm.tm_isdst = -1;
    *out = utc ? timegm(&tm) : mktime(&tm);
    return *out == (time_t)-1 ? -1 : 0;
}

static int tie_break(const char *a, const char *b) {
    if (!present(a) || !present(b)) return 0;
    if (!strcmp(a, b)) return 0;
    time_t ta, tb;
    if (!parse_date(a, &ta) && !parse_date(b, &tb))
        return ta > tb ? 1 : (ta < tb ? -1 : 0);
    int c = strcmp(a, b);
    return c > 0 ? 1 : (c < 0 ? -1 : 0);
}

int update_rules_compare(const char *a, const char *b,
                         const char *last_update_a, const char *last_update_b) {
    if (!present(a) && !present(b)) return tie_break(last_update_a, last_update_b);
    if (!present(a)) return -1;
    if (!present(b)) return 1;

    const char *pa, *ea, *pb, *eb;
    version_bounds(a, &pa, &ea);
    version_bounds(b, &pb, &eb);
    int any_a = has_tokens(pa, ea), any_b = has_tokens(pb, eb);
    if (!any_a && !any_b) return tie_break(last_update_a, last_update_b);
    if (!any_a) return -1;
    if (!any_b) return 1;

    for (;;) {
        Token ta, tb;
        int ha = next_token(&pa, ea, &ta), hb = next_token(&pb, eb, &tb);
        if (!ha && !hb) break;
        if (!ha) return tb.digit ? -1 : 1;   /* b continues: sub-version or pre-release */
        if (!hb) return ta.digit ? 1 : -1;
        if (ta.digit != tb.digit) return ta.digit ? 1 : -1;
        if (ta.digit) {
            while (ta.len > 1 && *ta.start == '0') { ta.start++; ta.len--; }
            while (tb.len > 1 && *tb.start == '0') { tb.start++; tb.len--; }
            if (ta.len != tb.len) return ta.len > tb.len ? 1 : -1;
            int c = memcmp(ta.start, tb.start, ta.len);
            if (c) return c > 0 ? 1 : -1;
        } else {
            size_t n = ta.len < tb.len ? ta.len : tb.len;
            int c = strncasecmp(ta.start, tb.start, n);
            if (c) return c > 0 ? 1 : -1;
            if (ta.len != tb.len) return ta.len > tb.len ? 1 : -1;
        }
    }
    return tie_break(last_update_a, last_update_b);
}

/* JS: checksum.trim().toLowerCase() comparison, only when both are present. */
static int checksums_differ(const char *a, const char *b) {
    if (!present(a) || !present(b)) return 0;
    const char *ea = a + strlen(a), *eb = b + strlen(b);
    while (a < ea && is_space(*a)) a++;
    while (ea > a && is_space(ea[-1])) ea--;
    while (b < eb && is_space(*b)) b++;
    while (eb > b && is_space(eb[-1])) eb--;
    /* An all-whitespace checksum is truthy in JS, so it still compares. */
    size_t la = (size_t)(ea - a), lb = (size_t)(eb - b);
    return la != lb || strncasecmp(a, b, la) != 0;
}

UpdateRulesStatus update_rules_status(const char *catalog_version, const char *catalog_last_update,
                                      const char *catalog_checksum,
                                      const char *installed_version, const char *installed_last_update,
                                      const char *installed_checksum) {
    int cmp = update_rules_compare(catalog_version, installed_version,
                                   catalog_last_update, installed_last_update);
    if (cmp > 0) return UPDATE_RULES_UPDATE;
    if (cmp < 0) return UPDATE_RULES_OLDER;
    return checksums_differ(catalog_checksum, installed_checksum) ? UPDATE_RULES_UPDATE
                                                                  : UPDATE_RULES_INSTALLED;
}
