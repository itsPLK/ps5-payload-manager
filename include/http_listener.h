#pragma once

#include <microhttpd.h>
#include <stdint.h>

typedef struct HttpListener HttpListener;

typedef enum {
    HTTP_LISTENER_ACTION_RETRY,
    HTTP_LISTENER_ACTION_BACKOFF,
    HTTP_LISTENER_ACTION_REBIND
} HttpListenerAction;

/* Classify poll() and accept() errors so transient client/resource errors do
 * not drop a healthy listener while invalidated sockets (such as PS5 SceNet
 * errno 163 / SCE_NET_ERETURN / 0x000000a3) trigger backoff + rebind instead
 * of a libmicrohttpd busy loop. */
HttpListenerAction http_listener_classify_poll_error(int err);
HttpListenerAction http_listener_classify_accept_error(int err);

/* Start libmicrohttpd in MHD_USE_NO_LISTEN_SOCKET mode with a dedicated
 * self-healing accept thread bound to `port` (0 binds an ephemeral port).
 * Returns NULL if initial bind/listen or MHD startup fails. */
HttpListener *http_listener_start(unsigned short port,
                                  MHD_AccessHandlerCallback handler,
                                  void *handler_cls,
                                  MHD_RequestCompletedCallback completed,
                                  void *completed_cls,
                                  int retry_backoff_ms);

/* Stop the accept thread cleanly (interrupting any backoff), close the listen
 * socket, and stop the underlying MHD daemon. */
void http_listener_stop(HttpListener *listener);

/* Request an asynchronous close + rebind of the listening socket. */
void http_listener_request_rebind(HttpListener *listener);

/* Observability helpers (primarily for diagnostics and tests). */
unsigned short http_listener_port(const HttpListener *listener);
uint64_t http_listener_rebind_count(const HttpListener *listener);
int http_listener_active_fd(const HttpListener *listener);
