#include "http_listener.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* Defined in src/utils.c */
void pldmgr_log(const char *fmt, ...);

#define HTTP_LISTENER_DEFAULT_BACKOFF_MS 1000
#define HTTP_LISTENER_RESOURCE_BACKOFF_MS 200
#define HTTP_LISTENER_THREAD_STACK_BYTES (1024 * 1024)

#ifndef HTTP_LISTENER_BACKLOG
#ifdef SOMAXCONN
#define HTTP_LISTENER_BACKLOG SOMAXCONN
#else
#define HTTP_LISTENER_BACKLOG 32
#endif
#endif

struct HttpListener {
    struct MHD_Daemon *daemon;
    pthread_t thread;
    int thread_started;
    int ctrl_pipe[2];
    unsigned short port;
    int retry_backoff_ms;
    atomic_int stop_requested;
    atomic_int active_fd;
    atomic_uint_fast64_t rebind_count;
};

HttpListenerAction http_listener_classify_poll_error(int err) {
    if (err == EINTR)
        return HTTP_LISTENER_ACTION_RETRY;
    if (err == ENOMEM)
        return HTTP_LISTENER_ACTION_BACKOFF;
    return HTTP_LISTENER_ACTION_REBIND;
}

HttpListenerAction http_listener_classify_accept_error(int err) {
    if (err == EINTR || err == EAGAIN || err == EWOULDBLOCK ||
        err == ECONNABORTED || err == ECONNRESET
#ifdef EPROTO
        || err == EPROTO
#endif
    ) {
        return HTTP_LISTENER_ACTION_RETRY;
    }
    if (err == EMFILE || err == ENFILE || err == ENOBUFS || err == ENOMEM) {
        return HTTP_LISTENER_ACTION_BACKOFF;
    }
    return HTTP_LISTENER_ACTION_REBIND;
}

static int set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0)
        return -1;
    if (fcntl(fd, F_SETFL, flags | O_NONBLOCK) < 0)
        return -1;
    return 0;
}

static int bind_listen_socket(unsigned short requested_port, unsigned short *bound_port, int *out_err) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        if (out_err) *out_err = errno;
        return -1;
    }

    int yes = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));

    if (set_nonblocking(fd) != 0) {
        if (out_err) *out_err = errno;
        close(fd);
        return -1;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(requested_port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(fd, HTTP_LISTENER_BACKLOG) != 0) {
        if (out_err) *out_err = errno;
        close(fd);
        return -1;
    }

    if (bound_port) {
        struct sockaddr_in actual;
        socklen_t len = sizeof(actual);
        if (getsockname(fd, (struct sockaddr *)&actual, &len) == 0) {
            *bound_port = ntohs(actual.sin_port);
        } else {
            *bound_port = requested_port;
        }
    }

    return fd;
}

/* Drain pending control commands. Returns:
 *   1 if stop was requested,
 *   2 if rebind was requested (and not stop),
 *   0 otherwise. */
static int drain_ctrl_pipe(int read_fd) {
    int saw_rebind = 0;
    char buf[32];
    for (;;) {
        ssize_t n = read(read_fd, buf, sizeof(buf));
        if (n > 0) {
            for (ssize_t i = 0; i < n; i++) {
                if (buf[i] == 'S')
                    return 1;
                if (buf[i] == 'R')
                    saw_rebind = 1;
            }
            continue;
        }
        if (n < 0 && errno == EINTR)
            continue;
        break;
    }
    return saw_rebind ? 2 : 0;
}

/* Sleep up to `delay_ms` while remaining interruptible by ctrl_pipe.
 * Returns 1 if stop was requested, 0 otherwise. */
static int wait_interruptible_ms(struct HttpListener *listener, int delay_ms) {
    if (atomic_load(&listener->stop_requested))
        return 1;
    if (delay_ms <= 0)
        return 0;

    struct pollfd pfd;
    pfd.fd = listener->ctrl_pipe[0];
    pfd.events = POLLIN;
    pfd.revents = 0;

    int rc = poll(&pfd, 1, delay_ms);
    if (rc > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR))) {
        int cmd = drain_ctrl_pipe(listener->ctrl_pipe[0]);
        if (cmd == 1 || (pfd.revents & (POLLHUP | POLLERR)))
            return 1;
    }
    return atomic_load(&listener->stop_requested) ? 1 : 0;
}

static void close_listen_fd(struct HttpListener *listener, int *listen_fd) {
    if (*listen_fd >= 0) {
        int fd = *listen_fd;
        atomic_store(&listener->active_fd, -1);
        *listen_fd = -1;
        close(fd);
    }
}

static int rebind_until_ready(struct HttpListener *listener, int *listen_fd) {
    int logged_retry_err = 0;

    close_listen_fd(listener, listen_fd);

    while (!atomic_load(&listener->stop_requested)) {
        if (wait_interruptible_ms(listener, listener->retry_backoff_ms))
            return -1;

        int bind_err = 0;
        int new_fd = bind_listen_socket(listener->port, NULL, &bind_err);
        if (new_fd >= 0) {
            *listen_fd = new_fd;
            atomic_store(&listener->active_fd, new_fd);
            atomic_fetch_add(&listener->rebind_count, 1);
            pldmgr_log("[PLDMGR] HTTP listener recovered on port %u\n",
                       (unsigned)listener->port);
            return 0;
        }

        if (!logged_retry_err) {
            pldmgr_log("[PLDMGR] HTTP listener rebind on port %u failed (errno %d: %s); retrying...\n",
                       (unsigned)listener->port, bind_err, strerror(bind_err));
            logged_retry_err = 1;
        }
    }

    return -1;
}

static void handoff_client(struct HttpListener *listener, int client_fd,
                           const struct sockaddr_storage *addr, socklen_t addrlen) {
    struct sockaddr_in clean_in;
    const struct sockaddr *sa = NULL;
    socklen_t sa_len = 0;

    if (addr && addrlen >= (socklen_t)sizeof(struct sockaddr_in) &&
        addr->ss_family == AF_INET) {
        const struct sockaddr_in *in = (const struct sockaddr_in *)addr;
        memset(&clean_in, 0, sizeof(clean_in));
        clean_in.sin_family = AF_INET;
        clean_in.sin_port = in->sin_port;
        clean_in.sin_addr = in->sin_addr;
        sa = (const struct sockaddr *)&clean_in;
        sa_len = (socklen_t)sizeof(clean_in);
    }

    /* With sa == NULL/0 or a sanitized AF_INET sockaddr_in (zeroed sin_len on
     * BSD/PS5), MHD_add_connection always takes ownership of client_fd and
     * closes it on all error paths. */
    (void)MHD_add_connection(listener->daemon, client_fd, sa, sa_len);
}

static void *listener_thread_main(void *arg) {
    struct HttpListener *listener = (struct HttpListener *)arg;
    int listen_fd = atomic_load(&listener->active_fd);

    while (!atomic_load(&listener->stop_requested)) {
        if (listen_fd < 0) {
            if (rebind_until_ready(listener, &listen_fd) != 0)
                break;
            continue;
        }

        struct pollfd pfds[2];
        pfds[0].fd = listen_fd;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        pfds[1].fd = listener->ctrl_pipe[0];
        pfds[1].events = POLLIN;
        pfds[1].revents = 0;

        int rc = poll(pfds, 2, -1);
        if (atomic_load(&listener->stop_requested))
            break;

        if (rc < 0) {
            int err = errno;
            HttpListenerAction action = http_listener_classify_poll_error(err);
            if (action == HTTP_LISTENER_ACTION_RETRY)
                continue;
            if (action == HTTP_LISTENER_ACTION_BACKOFF) {
                if (wait_interruptible_ms(listener, HTTP_LISTENER_RESOURCE_BACKOFF_MS))
                    break;
                continue;
            }
            pldmgr_log("[PLDMGR] HTTP listener poll on port %u failed (errno %d: %s); rebinding...\n",
                       (unsigned)listener->port, err, strerror(err));
            if (rebind_until_ready(listener, &listen_fd) != 0)
                break;
            continue;
        }

        if (pfds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            int cmd = drain_ctrl_pipe(listener->ctrl_pipe[0]);
            if (cmd == 1 || (pfds[1].revents & (POLLHUP | POLLERR)))
                break;
            if (cmd == 2) {
                pldmgr_log("[PLDMGR] HTTP listener rebind requested on port %u\n",
                           (unsigned)listener->port);
                if (rebind_until_ready(listener, &listen_fd) != 0)
                    break;
                continue;
            }
        }

        if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            int so_err = 0;
            socklen_t so_len = sizeof(so_err);
            if (getsockopt(listen_fd, SOL_SOCKET, SO_ERROR, &so_err, &so_len) != 0)
                so_err = errno;
            pldmgr_log("[PLDMGR] HTTP listener socket on port %u invalidated (revents=0x%x, err=%d: %s); rebinding...\n",
                       (unsigned)listener->port, (unsigned)pfds[0].revents,
                       so_err, strerror(so_err));
            if (rebind_until_ready(listener, &listen_fd) != 0)
                break;
            continue;
        }

        if (!(pfds[0].revents & POLLIN))
            continue;

        for (;;) {
            if (atomic_load(&listener->stop_requested))
                break;

            struct sockaddr_storage client_addr;
            socklen_t client_len = sizeof(client_addr);
            memset(&client_addr, 0, sizeof(client_addr));

            int client_fd = accept(listen_fd, (struct sockaddr *)&client_addr, &client_len);
            if (client_fd >= 0) {
                handoff_client(listener, client_fd, &client_addr, client_len);
                continue;
            }

            int err = errno;
            if (err == EAGAIN || err == EWOULDBLOCK)
                break;

            HttpListenerAction action = http_listener_classify_accept_error(err);
            if (action == HTTP_LISTENER_ACTION_RETRY)
                continue;
            if (action == HTTP_LISTENER_ACTION_BACKOFF) {
                if (wait_interruptible_ms(listener, HTTP_LISTENER_RESOURCE_BACKOFF_MS))
                    goto out;
                break;
            }

            pldmgr_log("[PLDMGR] HTTP listener accept on port %u failed (errno %d: %s); rebinding...\n",
                       (unsigned)listener->port, err, strerror(err));
            if (rebind_until_ready(listener, &listen_fd) != 0)
                goto out;
            break;
        }
    }

out:
    close_listen_fd(listener, &listen_fd);
    return NULL;
}

HttpListener *http_listener_start(unsigned short port,
                                  MHD_AccessHandlerCallback handler,
                                  void *handler_cls,
                                  MHD_RequestCompletedCallback completed,
                                  void *completed_cls,
                                  int retry_backoff_ms) {
    struct HttpListener *listener = calloc(1, sizeof(*listener));
    if (!listener)
        return NULL;

    listener->ctrl_pipe[0] = -1;
    listener->ctrl_pipe[1] = -1;
    listener->retry_backoff_ms = retry_backoff_ms > 0 ? retry_backoff_ms : HTTP_LISTENER_DEFAULT_BACKOFF_MS;
    atomic_init(&listener->stop_requested, 0);
    atomic_init(&listener->active_fd, -1);
    atomic_init(&listener->rebind_count, 0);

    if (pipe(listener->ctrl_pipe) != 0 ||
        set_nonblocking(listener->ctrl_pipe[0]) != 0 ||
        set_nonblocking(listener->ctrl_pipe[1]) != 0) {
        goto fail;
    }

    int bind_err = 0;
    unsigned short actual_port = port;
    int listen_fd = bind_listen_socket(port, &actual_port, &bind_err);
    if (listen_fd < 0) {
        pldmgr_log("[PLDMGR] Failed to bind HTTP listener on port %u (errno %d: %s)\n",
                   (unsigned)port, bind_err, strerror(bind_err));
        goto fail;
    }
    listener->port = actual_port;
    atomic_store(&listener->active_fd, listen_fd);

    listener->daemon = MHD_start_daemon(
        MHD_USE_THREAD_PER_CONNECTION | MHD_USE_NO_LISTEN_SOCKET | MHD_USE_ITC,
        0,
        NULL, NULL, handler, handler_cls,
        MHD_OPTION_NOTIFY_COMPLETED, completed, completed_cls,
        MHD_OPTION_THREAD_STACK_SIZE, (size_t)HTTP_LISTENER_THREAD_STACK_BYTES,
        MHD_OPTION_END);
    if (!listener->daemon) {
        close(listen_fd);
        atomic_store(&listener->active_fd, -1);
        goto fail;
    }

    if (pthread_create(&listener->thread, NULL, listener_thread_main, listener) != 0) {
        MHD_stop_daemon(listener->daemon);
        listener->daemon = NULL;
        close(listen_fd);
        atomic_store(&listener->active_fd, -1);
        goto fail;
    }
    listener->thread_started = 1;
    return listener;

fail:
    if (listener->ctrl_pipe[0] >= 0) close(listener->ctrl_pipe[0]);
    if (listener->ctrl_pipe[1] >= 0) close(listener->ctrl_pipe[1]);
    free(listener);
    return NULL;
}

static void send_ctrl_cmd(struct HttpListener *listener, char cmd) {
    if (!listener || listener->ctrl_pipe[1] < 0)
        return;
    ssize_t rc;
    do {
        rc = write(listener->ctrl_pipe[1], &cmd, 1);
    } while (rc < 0 && errno == EINTR);
}

void http_listener_request_rebind(HttpListener *listener) {
    if (!listener || atomic_load(&listener->stop_requested))
        return;
    send_ctrl_cmd(listener, 'R');
}

void http_listener_stop(HttpListener *listener) {
    if (!listener)
        return;

    atomic_store(&listener->stop_requested, 1);
    send_ctrl_cmd(listener, 'S');

    if (listener->thread_started) {
        pthread_join(listener->thread, NULL);
        listener->thread_started = 0;
    }

    int leftover_fd = atomic_exchange(&listener->active_fd, -1);
    if (leftover_fd >= 0)
        close(leftover_fd);

    if (listener->daemon) {
        MHD_stop_daemon(listener->daemon);
        listener->daemon = NULL;
    }

    if (listener->ctrl_pipe[0] >= 0) close(listener->ctrl_pipe[0]);
    if (listener->ctrl_pipe[1] >= 0) close(listener->ctrl_pipe[1]);
    free(listener);
}

unsigned short http_listener_port(const HttpListener *listener) {
    return listener ? listener->port : 0;
}

uint64_t http_listener_rebind_count(const HttpListener *listener) {
    return listener ? atomic_load(&listener->rebind_count) : 0;
}

int http_listener_active_fd(const HttpListener *listener) {
    return listener ? atomic_load(&listener->active_fd) : -1;
}
