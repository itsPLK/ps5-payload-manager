#ifndef HTTP_PROBE_H
#define HTTP_PROBE_H

/* Checks that our own web server still answers on loopback by sending a
 * minimal GET /version and waiting for an HTTP status line.
 * Returns 0 when the server responds within timeout_ms, -1 otherwise. */
int http_probe_local(unsigned short port, int timeout_ms);

#endif
