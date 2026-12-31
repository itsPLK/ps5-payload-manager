#include "http_listener.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t g_log_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_log_buf[16384];
static size_t g_log_len = 0;

void pldmgr_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    pthread_mutex_lock(&g_log_mu);
    if (g_log_len + 1 < sizeof(g_log_buf)) {
        int n = vsnprintf(g_log_buf + g_log_len, sizeof(g_log_buf) - g_log_len, fmt, ap);
        if (n > 0) {
            size_t avail = sizeof(g_log_buf) - 1 - g_log_len;
            g_log_len += (size_t)n < avail ? (size_t)n : avail;
        }
    }
    pthread_mutex_unlock(&g_log_mu);
    va_end(ap);
}

static size_t count_log_substr(const char *needle) {
    size_t count = 0;
    size_t nlen = strlen(needle);
    if (nlen == 0) return 0;
    pthread_mutex_lock(&g_log_mu);
    const char *p = g_log_buf;
    while ((p = strstr(p, needle)) != NULL) {
        count++;
        p += nlen;
    }
    pthread_mutex_unlock(&g_log_mu);
    return count;
}

static void reset_logs(void) {
    pthread_mutex_lock(&g_log_mu);
    g_log_buf[0] = '\0';
    g_log_len = 0;
    pthread_mutex_unlock(&g_log_mu);
}

static atomic_int g_completed_calls = 0;

static enum MHD_Result test_handler(void *cls,
                                    struct MHD_Connection *conn,
                                    const char *url,
                                    const char *method,
                                    const char *version,
                                    const char *upload_data,
                                    size_t *upload_data_size,
                                    void **con_cls) {
    (void)cls; (void)method; (void)version; (void)upload_data; (void)upload_data_size;
    if (*con_cls == NULL) {
        *con_cls = (void *)1;
        return MHD_YES;
    }
    const char *body = (strcmp(url, "/version") == 0) ? "0.6.7-test" : "not-found";
    unsigned int status = (strcmp(url, "/version") == 0) ? MHD_HTTP_OK : MHD_HTTP_NOT_FOUND;
    struct MHD_Response *resp = MHD_create_response_from_buffer(
        strlen(body), (void *)body, MHD_RESPMEM_PERSISTENT);
    enum MHD_Result ret = MHD_queue_response(conn, status, resp);
    MHD_destroy_response(resp);
    return ret;
}

static void test_completed(void *cls,
                           struct MHD_Connection *conn,
                           void **con_cls,
                           enum MHD_RequestTerminationCode toe) {
    (void)cls; (void)conn; (void)con_cls; (void)toe;
    atomic_fetch_add(&g_completed_calls, 1);
}

static double now_mono_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static double now_cpu_sec(void) {
    struct timespec ts;
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static int http_get_version(unsigned short port, char *body_out, size_t body_cap) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }

    const char *req = "GET /version HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
    if (send(fd, req, strlen(req), 0) != (ssize_t)strlen(req)) {
        close(fd);
        return -1;
    }

    char buf[1024];
    size_t total = 0;
    while (total + 1 < sizeof(buf)) {
        ssize_t n = recv(fd, buf + total, sizeof(buf) - 1 - total, 0);
        if (n <= 0) break;
        total += (size_t)n;
    }
    buf[total] = '\0';
    close(fd);

    if (strncmp(buf, "HTTP/1.1 200", 12) != 0)
        return -1;

    char *sep = strstr(buf, "\r\n\r\n");
    if (!sep) return -1;
    if (body_out && body_cap > 0) {
        snprintf(body_out, body_cap, "%s", sep + 4);
    }
    return 0;
}

static int bind_blocker_socket(unsigned short port, unsigned short *bound_port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 8) != 0) {
        close(fd);
        return -1;
    }

    if (bound_port) {
        struct sockaddr_in actual;
        socklen_t len = sizeof(actual);
        if (getsockname(fd, (struct sockaddr *)&actual, &len) == 0)
            *bound_port = ntohs(actual.sin_port);
        else
            *bound_port = port;
    }
    return fd;
}

static int wait_for_rebind(const HttpListener *l, uint64_t min_count, double timeout_s) {
    double deadline = now_mono_sec() + timeout_s;
    while (now_mono_sec() < deadline) {
        if (http_listener_rebind_count(l) >= min_count && http_listener_active_fd(l) >= 0)
            return 0;
        usleep(10000);
    }
    return -1;
}

static int wait_for_closed_fd(const HttpListener *l, double timeout_s) {
    double deadline = now_mono_sec() + timeout_s;
    while (now_mono_sec() < deadline) {
        if (http_listener_active_fd(l) < 0)
            return 0;
        usleep(5000);
    }
    return -1;
}

static int test_classify(void) {
    /* PS5 SceNet errno 163 (0x000000a3 / SCE_NET_ERETURN) must always rebind */
    if (http_listener_classify_poll_error(163) != HTTP_LISTENER_ACTION_REBIND) return 1;
    if (http_listener_classify_accept_error(163) != HTTP_LISTENER_ACTION_REBIND) return 2;

    /* Invalidated / broken socket errors must rebind */
    if (http_listener_classify_poll_error(EBADF) != HTTP_LISTENER_ACTION_REBIND) return 3;
    if (http_listener_classify_poll_error(EINVAL) != HTTP_LISTENER_ACTION_REBIND) return 4;
    if (http_listener_classify_accept_error(EBADF) != HTTP_LISTENER_ACTION_REBIND) return 5;
    if (http_listener_classify_accept_error(EINVAL) != HTTP_LISTENER_ACTION_REBIND) return 6;
    if (http_listener_classify_accept_error(ENOTSOCK) != HTTP_LISTENER_ACTION_REBIND) return 7;
    if (http_listener_classify_accept_error(ENETDOWN) != HTTP_LISTENER_ACTION_REBIND) return 8;

    /* Transient errors must retry without dropping the listener */
    if (http_listener_classify_poll_error(EINTR) != HTTP_LISTENER_ACTION_RETRY) return 9;
    if (http_listener_classify_accept_error(EINTR) != HTTP_LISTENER_ACTION_RETRY) return 10;
    if (http_listener_classify_accept_error(EAGAIN) != HTTP_LISTENER_ACTION_RETRY) return 11;
    if (http_listener_classify_accept_error(EWOULDBLOCK) != HTTP_LISTENER_ACTION_RETRY) return 12;
    if (http_listener_classify_accept_error(ECONNABORTED) != HTTP_LISTENER_ACTION_RETRY) return 13;
    if (http_listener_classify_accept_error(ECONNRESET) != HTTP_LISTENER_ACTION_RETRY) return 14;
#ifdef EPROTO
    if (http_listener_classify_accept_error(EPROTO) != HTTP_LISTENER_ACTION_RETRY) return 15;
#endif

    /* Resource exhaustion backs off without tearing down the listener */
    if (http_listener_classify_poll_error(ENOMEM) != HTTP_LISTENER_ACTION_BACKOFF) return 16;
    if (http_listener_classify_accept_error(EMFILE) != HTTP_LISTENER_ACTION_BACKOFF) return 17;
    if (http_listener_classify_accept_error(ENFILE) != HTTP_LISTENER_ACTION_BACKOFF) return 18;
    if (http_listener_classify_accept_error(ENOBUFS) != HTTP_LISTENER_ACTION_BACKOFF) return 19;
    if (http_listener_classify_accept_error(ENOMEM) != HTTP_LISTENER_ACTION_BACKOFF) return 20;

    printf("PASS classify\n");
    return 0;
}

static int test_serve(void) {
    reset_logs();
    atomic_store(&g_completed_calls, 0);

    HttpListener *l = http_listener_start(0, test_handler, NULL, test_completed, NULL, 80);
    if (!l) return 1;

    unsigned short port = http_listener_port(l);
    char body[64];
    for (int i = 0; i < 5; i++) {
        if (http_get_version(port, body, sizeof(body)) != 0 || strcmp(body, "0.6.7-test") != 0) {
            http_listener_stop(l);
            return 2;
        }
    }

    if (http_listener_rebind_count(l) != 0) {
        http_listener_stop(l);
        return 3;
    }

    http_listener_stop(l);
    if (atomic_load(&g_completed_calls) < 5) return 4;

    printf("PASS serve port=%u completed=%d\n", port, atomic_load(&g_completed_calls));
    return 0;
}

static int test_recover_shutdown(void) {
    reset_logs();
    HttpListener *l = http_listener_start(0, test_handler, NULL, test_completed, NULL, 80);
    if (!l) return 1;

    unsigned short port = http_listener_port(l);
    char body[64];
    if (http_get_version(port, body, sizeof(body)) != 0) {
        http_listener_stop(l);
        return 2;
    }

    int old_fd = http_listener_active_fd(l);
    if (old_fd < 0) {
        http_listener_stop(l);
        return 3;
    }

    /* Invalidate the listening socket while running (exact fault that puts
     * stock MHD_start_daemon into a ~90% CPU busy loop). */
    shutdown(old_fd, SHUT_RDWR);

    if (wait_for_rebind(l, 1, 3.0) != 0) {
        http_listener_stop(l);
        return 4;
    }

    if (http_get_version(port, body, sizeof(body)) != 0 || strcmp(body, "0.6.7-test") != 0) {
        http_listener_stop(l);
        return 5;
    }

    /* Verify no post-recovery CPU spin over 300ms. */
    double w0 = now_mono_sec(), c0 = now_cpu_sec();
    usleep(300000);
    double pct = ((now_cpu_sec() - c0) / (now_mono_sec() - w0)) * 100.0;

    http_listener_stop(l);

    if (pct > 15.0) {
        fprintf(stderr, "CPU spin detected after recovery: %.2f%%\n", pct);
        return 6;
    }
    if (count_log_substr("HTTP listener recovered on port") < 1)
        return 7;

    printf("PASS recover-shutdown port=%u cpu_pct=%.2f\n", port, pct);
    return 0;
}

static int test_recover_occupied(void) {
    reset_logs();
    HttpListener *l = http_listener_start(0, test_handler, NULL, test_completed, NULL, 120);
    if (!l) return 1;

    unsigned short port = http_listener_port(l);
    int old_fd = http_listener_active_fd(l);
    if (old_fd < 0) {
        http_listener_stop(l);
        return 2;
    }

    shutdown(old_fd, SHUT_RDWR);
    if (wait_for_closed_fd(l, 2.0) != 0) {
        http_listener_stop(l);
        return 3;
    }

    /* Occupy the port while the listener is in its initial 120ms backoff. */
    int blocker = bind_blocker_socket(port, NULL);
    if (blocker < 0) {
        http_listener_stop(l);
        return 4;
    }

    double w0 = now_mono_sec(), c0 = now_cpu_sec();
    usleep(400000); /* ~3 failed rebind attempts */
    double pct = ((now_cpu_sec() - c0) / (now_mono_sec() - w0)) * 100.0;

    uint64_t mid_rebinds = http_listener_rebind_count(l);
    size_t err_logs = count_log_substr("rebind on port");

    close(blocker);

    if (mid_rebinds != 0) {
        http_listener_stop(l);
        return 5;
    }
    if (pct > 15.0) {
        fprintf(stderr, "CPU spin during occupied-port backoff: %.2f%%\n", pct);
        http_listener_stop(l);
        return 6;
    }
    if (err_logs != 1) {
        fprintf(stderr, "Expected rate-limited rebind failure log == 1, got %zu\n", err_logs);
        http_listener_stop(l);
        return 7;
    }

    if (wait_for_rebind(l, 1, 3.0) != 0) {
        http_listener_stop(l);
        return 8;
    }

    char body[64];
    if (http_get_version(port, body, sizeof(body)) != 0 || strcmp(body, "0.6.7-test") != 0) {
        http_listener_stop(l);
        return 9;
    }

    http_listener_stop(l);
    printf("PASS recover-occupied port=%u cpu_pct=%.2f err_logs=%zu\n", port, pct, err_logs);
    return 0;
}

static int test_request_rebind(void) {
    reset_logs();
    HttpListener *l = http_listener_start(0, test_handler, NULL, test_completed, NULL, 50);
    if (!l) return 1;

    unsigned short port = http_listener_port(l);
    char body[64];
    if (http_get_version(port, body, sizeof(body)) != 0) {
        http_listener_stop(l);
        return 2;
    }

    http_listener_request_rebind(l);
    if (wait_for_rebind(l, 1, 3.0) != 0) {
        http_listener_stop(l);
        return 3;
    }

    if (http_get_version(port, body, sizeof(body)) != 0 || strcmp(body, "0.6.7-test") != 0) {
        http_listener_stop(l);
        return 4;
    }

    http_listener_stop(l);
    printf("PASS request-rebind port=%u\n", port);
    return 0;
}

static int test_stop_during_backoff(void) {
    reset_logs();
    HttpListener *l = http_listener_start(0, test_handler, NULL, test_completed, NULL, 10000);
    if (!l) return 1;

    int old_fd = http_listener_active_fd(l);
    shutdown(old_fd, SHUT_RDWR);
    if (wait_for_closed_fd(l, 2.0) != 0) {
        http_listener_stop(l);
        return 2;
    }

    double t0 = now_mono_sec();
    http_listener_stop(l);
    double elapsed_ms = (now_mono_sec() - t0) * 1000.0;

    if (elapsed_ms > 500.0) {
        fprintf(stderr, "http_listener_stop blocked during backoff: %.1f ms\n", elapsed_ms);
        return 3;
    }

    printf("PASS stop-during-backoff stop_ms=%.1f\n", elapsed_ms);
    return 0;
}

static int test_initial_bind_busy(void) {
    reset_logs();
    unsigned short busy_port = 0;
    int blocker = bind_blocker_socket(0, &busy_port);
    if (blocker < 0 || busy_port == 0) return 1;

    HttpListener *l = http_listener_start(busy_port, test_handler, NULL, test_completed, NULL, 50);
    close(blocker);

    if (l != NULL) {
        http_listener_stop(l);
        return 2;
    }

    printf("PASS initial-bind-busy port=%u\n", busy_port);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "usage: %s <scenario>\n", argv[0]);
        return 2;
    }
    const char *s = argv[1];
    if (strcmp(s, "classify") == 0) return test_classify();
    if (strcmp(s, "serve") == 0) return test_serve();
    if (strcmp(s, "recover-shutdown") == 0) return test_recover_shutdown();
    if (strcmp(s, "recover-occupied") == 0) return test_recover_occupied();
    if (strcmp(s, "request-rebind") == 0) return test_request_rebind();
    if (strcmp(s, "stop-during-backoff") == 0) return test_stop_during_backoff();
    if (strcmp(s, "initial-bind-busy") == 0) return test_initial_bind_busy();

    fprintf(stderr, "unknown scenario: %s\n", s);
    return 2;
}
