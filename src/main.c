/*
 * Payload Manager Core - Main Entry Point
 *
 * This is a native PS5 ELF daemon that hosts a web server
 * to manage payloads and system settings.
 *
 * All HTTP routing lives in http_server.c.
 * This file handles: process init, signal setup, MHD lifecycle, and watchdog.
 */

#include <microhttpd.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include "pldmgr.h"
#include "config.h"
#include "http_server.h"
#include "repository.h"
#include "slot.h"
#include "ps5_launcher.h"
#include "app_installer.h"
#include "process_mgr.h"
#include "log_server.h"
#include "http_probe.h"

#define DEFAULT_PORT MENU_PORT

/* Defined in http_server.c — set to 0 by /shutdown route */
extern volatile int http_keep_running;

static volatile sig_atomic_t resume_flag = 0;

static void handle_sigcont(int sig) { resume_flag = 1; }

/* PS5 System Calls (Internal) */
extern int sceNetCtlInit();
extern int sceUserServiceInitialize(void *);

__attribute__((used)) volatile const char pldmgr_version_sig[] = "PLDMGR_VER:" MENU_VERSION;

static struct MHD_Daemon *start_http_daemon(unsigned int port) {
    log_stream_start();
    struct MHD_Daemon *daemon = MHD_start_daemon(
        MHD_USE_THREAD_PER_CONNECTION | MHD_USE_DEBUG, port,
        NULL, NULL, &http_on_request, NULL,
        MHD_OPTION_NOTIFY_COMPLETED, &http_request_completed, NULL,
        MHD_OPTION_THREAD_STACK_SIZE, (size_t)(1024 * 1024),
        MHD_OPTION_END);
    if (!daemon) log_stream_stop();
    return daemon;
}

static void stop_http_daemon(struct MHD_Daemon *daemon) {
    log_stream_stop();
    MHD_stop_daemon(daemon);
}

int main(int argc, char *argv[]) {
    struct MHD_Daemon *daemon;
    unsigned short port = DEFAULT_PORT;
    pid_t pid;

    syscall(SYS_thr_set_name, -1, "pldmgr.elf");

    while ((pid = process_find_pid("pldmgr.elf")) > 0) {
        if (kill(pid, SIGKILL)) {
            pldmgr_log("[PLDMGR] kill failed for pid %d\n", pid);
            break;
        }
        sleep(1);
    }

    pldmgr_log("[PLDMGR] Starting Payload Manager v%s on port %d...\n",
               pldmgr_version_sig + 11, port);

    if (slot_storage_recover() != 0) {
        pldmgr_log("[PLDMGR] Storage recovery failed; startup stopped to preserve payloads.\n");
        return 1;
    }

    /* Run one-time migration to layout v2 if needed */
    slot_migrate_legacy();

    /* The loader transfer may encounter a closed socket before services start. */
    signal(SIGPIPE, SIG_IGN);
    char update_path[1024], update_version[64];
    if (repository_check_self_update(update_path, sizeof(update_path), update_version, sizeof(update_version))) {
        pldmgr_log("[PLDMGR] Handing off to self-update %s\n", update_version);
        if (ps5_launch_self_update(update_path) == 0) return 0;
        pldmgr_log("[PLDMGR] Self-update handoff failed; continuing startup.\n");
    }

    /* Initialize PS5 System Services */
    pldmgr_log("[PLDMGR] Initializing system services...\n");
    if (sceNetCtlInit() == 0) {
        pldmgr_log("[PLDMGR] Network Controller initialized.\n");
    }

    int user_prio = 256;
    if (sceUserServiceInitialize(&user_prio) == 0) {
        pldmgr_log("[PLDMGR] User Service initialized.\n");
    }

    /* Read startup config */
    PldmgrConfig cfg;
    config_read(&cfg);

    /* Install app if requested */
    if (cfg.auto_install_app) {
        pldmgr_install_app_if_needed();
    }

    /* Kill Disc Player if running (BD-JB host) and enabled in config */
    if (cfg.kill_disc_player) {
        ps5_kill_disc_player();
    }

    /* Signal Resilience */
    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    signal(SIGTERM, SIG_IGN);
    signal(SIGALRM, SIG_IGN);
    signal(SIGCONT, handle_sigcont);

    /* Start the MHD daemon with a 1MB stack per connection thread */
    daemon = start_http_daemon(port);

    if (NULL == daemon) {
        pldmgr_log("[PLDMGR] Failed to start HTTP daemon!\n");
        pldmgr_notify("Error: HTTP Server Failed\nPort 8084 may be busy");
        return 1;
    }

    pldmgr_log("[PLDMGR] Server is running. Visit /shutdown to exit.\n");

    /* Try cache refresh */
    repository_ensure_fresh(0);

    /* Startup Notification - Only show if browser autostart is off */
    char current_ip[64] = "unknown";
    pldmgr_get_local_ip(current_ip, sizeof(current_ip));

    if (!cfg.auto_browser_open) {
        if (strcmp(current_ip, "unknown") != 0) {
            pldmgr_notify("Payload Manager v%s\nIP: %s\nPort: %d", MENU_VERSION,
                          current_ip, port);
        } else {
            pldmgr_notify("Payload Manager v%s\nWaiting for Network...", MENU_VERSION);
        }
    }

    /* Start Autoload Sequence (if config exists) */
    pldmgr_autoload_start();

    if (cfg.auto_browser_open) {
        char browser_url[128];
        snprintf(browser_url, sizeof(browser_url), "http://127.0.0.1:%d", port);
        ps5_launch_browser(browser_url);
    }

    /* Watchdog and main loop */
    int network_check_timer = 0;
    int probe_failures = 0;
    while (http_keep_running) {
        usleep(100000); /* 100ms sleep */

        /* Immediate Wake-up Recovery */
        if (resume_flag) {
            resume_flag = 0;
            pldmgr_log("[PLDMGR] Console resumed from standby. Restarting "
                       "server...\n");
            pldmgr_autoload_reset();

            /* Force full server restart — the old socket is likely dead */
            if (daemon)
                stop_http_daemon(daemon);

            usleep(1000000); /* 1s for network stack to stabilize */

            daemon = start_http_daemon(port);

            if (daemon) {
                /* Re-read current IP */
                if (pldmgr_get_local_ip(current_ip, sizeof(current_ip)) != 0)
                    strcpy(current_ip, "unknown");
                pldmgr_log("[PLDMGR] Server restarted after standby. IP: %s\n",
                           current_ip);
            } else {
                pldmgr_log("[PLDMGR] !!! Failed to restart server after standby!\n");
                pldmgr_notify("Payload Manager: Server restart failed after standby");
                strcpy(current_ip, "unknown");
            }

            /* Reset timer so we don't immediately re-check */
            network_check_timer = 0;
        }

        /* Network Watchdog (every 5 seconds) */
        if (++network_check_timer >= 50) {
            network_check_timer = 0;
            struct MHD_Daemon *before_network_check = daemon;
            char new_ip[64] = "unknown";
            int has_ip = (pldmgr_get_local_ip(new_ip, sizeof(new_ip)) == 0);

            if (has_ip && (strcmp(new_ip, current_ip) != 0 ||
                           strcmp(current_ip, "unknown") == 0)) {
                pldmgr_log("[PLDMGR] Network state refresh: %s -> %s. Restarting "
                           "server...\n",
                           current_ip, new_ip);
                if (daemon)
                    stop_http_daemon(daemon);

                usleep(800000);

                daemon = start_http_daemon(port);

                if (daemon) {
                    strcpy(current_ip, new_ip);
                    pldmgr_log("[PLDMGR] Server restored on %s:%d\n", current_ip, port);
                    pldmgr_notify("Payload Manager: Service Restored\nIP: %s", current_ip);
                } else {
                    pldmgr_log("[PLDMGR] !!! Failed to restore server!\n");
                }
            } else if (!has_ip && strcmp(current_ip, "unknown") != 0) {
                pldmgr_log("[PLDMGR] Network lost (was %s). Restarting server "
                           "for loopback...\n", current_ip);
                strcpy(current_ip, "unknown");

                /* Restart daemon to ensure clean socket for loopback */
                if (daemon)
                    stop_http_daemon(daemon);

                usleep(300000);

                daemon = start_http_daemon(port);

                if (daemon) {
                    pldmgr_log("[PLDMGR] Server restarted after network loss "
                               "(loopback only)\n");
                } else {
                    pldmgr_log("[PLDMGR] !!! Failed to restart server after "
                               "network loss!\n");
                    pldmgr_notify("Payload Manager: Server restart failed");
                }
            }

            /* Liveness check (#166): after Rest Mode the listener can be dead
             * while the IP is unchanged and no SIGCONT arrives, so neither
             * path above fires. Ask our own server for /version on loopback
             * and restart it after two consecutive failures. Skipped when
             * the network checks above just restarted it. */
            if (daemon == before_network_check) {
                if (!daemon) {
                    daemon = start_http_daemon(port);
                    if (daemon)
                        pldmgr_log("[PLDMGR] Server started after earlier failure.\n");
                    probe_failures = 0;
                } else if (http_probe_local(port, 2000) != 0) {
                    if (++probe_failures >= 2) {
                        pldmgr_log("[PLDMGR] Server not responding on loopback. "
                                   "Restarting server...\n");
                        stop_http_daemon(daemon);
                        usleep(300000);
                        daemon = start_http_daemon(port);
                        if (daemon) {
                            pldmgr_log("[PLDMGR] Server restarted after failed health check.\n");
                            pldmgr_notify("Payload Manager: Service Restored");
                        } else {
                            pldmgr_log("[PLDMGR] !!! Failed to restart server after "
                                       "failed health check!\n");
                        }
                        probe_failures = 0;
                    }
                } else {
                    probe_failures = 0;
                }
            } else {
                probe_failures = 0;
            }
        }
    }

    pldmgr_log("[PLDMGR] Shutting down...\n");
    pldmgr_autoload_stop();

    if (daemon)
        stop_http_daemon(daemon);

    sleep(1);

    return 0;
}
