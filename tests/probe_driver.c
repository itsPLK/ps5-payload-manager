/* Loopback health probe against real sockets: a healthy server, a refused
 * port, a listener nobody services, and wrong or fragmented replies. */
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#include "http_probe.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %d: %s (%s)\n", __LINE__, #x, mode); exit(1); } } while (0)
static const char *mode;
static int listener = -1;

static long long now_ms(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000; }

static unsigned short open_listener(void) {
    listener = socket(AF_INET, SOCK_STREAM, 0); CHECK(listener >= 0);
    struct sockaddr_in a = {0}; a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(!bind(listener, (struct sockaddr *)&a, sizeof(a))); CHECK(!listen(listener, 4));
    socklen_t len = sizeof(a); CHECK(!getsockname(listener, (struct sockaddr *)&a, &len));
    return ntohs(a.sin_port);
}

static void *serve(void *unused) {
    (void)unused;
    int c = accept(listener, NULL, NULL); if (c < 0) return NULL;
    char req[256]; ssize_t n = recv(c, req, sizeof(req) - 1, 0); CHECK(n > 0); req[n] = 0;
    CHECK(!strncmp(req, "GET /version HTTP/1.0\r\n", 23));
    if (!strcmp(mode, "ok")) CHECK(send(c, "HTTP/1.1 200 OK\r\n\r\n0.6.3", 24, 0) == 24);
    else if (!strcmp(mode, "garbage")) CHECK(send(c, "NOPE NOPE", 9, 0) == 9);
    else if (!strcmp(mode, "fragmented")) {
        CHECK(send(c, "HTT", 3, 0) == 3); usleep(50000); CHECK(send(c, "P/1.1 200 OK\r\n\r\n", 16, 0) == 16);
    } else if (!strcmp(mode, "silent")) usleep(600000);
    close(c);
    return NULL;
}

int main(int argc, char **argv) {
    CHECK(argc == 2); mode = argv[1];
    unsigned short port = open_listener();
    pthread_t thread; int threaded = 0;
    if (!strcmp(mode, "refused")) { close(listener); listener = -1; }
    else if (strcmp(mode, "backlog")) { CHECK(!pthread_create(&thread, NULL, serve, NULL)); threaded = 1; }
    long long started = now_ms();
    int rc = http_probe_local(port, 300);
    long long elapsed = now_ms() - started;
    int healthy = !strcmp(mode, "ok") || !strcmp(mode, "fragmented");
    CHECK(healthy ? rc == 0 : rc == -1);
    if (!strcmp(mode, "refused")) CHECK(elapsed < 100);
    if (!strcmp(mode, "silent") || !strcmp(mode, "backlog")) CHECK(elapsed >= 290 && elapsed < 1000);
    if (threaded) CHECK(!pthread_join(thread, NULL));
    if (listener >= 0) close(listener);
    printf("Probe: %s passed (rc=%d, elapsed=%lldms)\n", mode, rc, elapsed);
    return 0;
}
