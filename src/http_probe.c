#include "http_probe.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static long long probe_now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static int probe_wait(int fd, short events, long long deadline) {
    for (;;) {
        long long left = deadline - probe_now_ms();
        if (left <= 0) return -1;
        struct pollfd p = { .fd = fd, .events = events };
        int ready = poll(&p, 1, (int)left);
        if (ready > 0) return (p.revents & events) ? 0 : -1;
        if (ready < 0 && errno != EINTR) return -1;
    }
}

/* After Rest Mode the listener can be dead while the IP is unchanged and no
 * SIGCONT arrives (#166). A real request, not just a TCP connect, also
 * catches a listener that accepts but is never serviced. */
int http_probe_local(unsigned short port, int timeout_ms) {
    long long deadline = probe_now_ms() + timeout_ms;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int rc = -1;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0) goto done;

    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        if (errno != EINPROGRESS && errno != EINTR) goto done;
        if (probe_wait(fd, POLLOUT, deadline)) goto done;
        int socket_error = 0;
        socklen_t length = sizeof(socket_error);
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &socket_error, &length) || socket_error) goto done;
    }

    char request[96];
    int n = snprintf(request, sizeof(request),
                     "GET /version HTTP/1.0\r\nHost: 127.0.0.1:%u\r\n\r\n", (unsigned)port);
    for (int sent = 0; sent < n; ) {
        ssize_t w = send(fd, request + sent, (size_t)(n - sent), 0);
        if (w > 0) { sent += (int)w; continue; }
        if (w < 0 && errno == EINTR) continue;
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && !probe_wait(fd, POLLOUT, deadline)) continue;
        goto done;
    }

    char reply[16];
    size_t got = 0;
    while (got < 7) {
        if (probe_wait(fd, POLLIN, deadline)) goto done;
        ssize_t r = recv(fd, reply + got, sizeof(reply) - 1 - got, 0);
        if (r > 0) { got += (size_t)r; continue; }
        if (r < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) continue;
        goto done;
    }
    rc = memcmp(reply, "HTTP/1.", 7) ? -1 : 0;
done:
    close(fd);
    return rc;
}
