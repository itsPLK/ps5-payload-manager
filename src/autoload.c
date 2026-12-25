#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>
#include "pldmgr.h"
#include "autoload.h"
#include "config.h"
#include "json_helpers.h"
#include "slot.h"
#include "ps5_launcher.h"
#include "shell_ui.h"

#ifndef PLDMGR_RETURN_HOME_DELAY_MS
#define PLDMGR_RETURN_HOME_DELAY_MS 3000
#endif
#ifndef PLDMGR_FRONTEND_WAIT_MS
#define PLDMGR_FRONTEND_WAIT_MS 5000
#endif
#define MAX_SEQUENCE_TEXT 4095
#define MAX_ENTRY_TEXT 511
#define MAX_ENTRY_DELAY_MS 3600000

/* Ownership lock serializes start/stop/join; worker uses only state_mutex.
 * Never hold state_mutex during join, filesystem access, notifications or launch. */
static pthread_mutex_t lifecycle_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t state_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t state_cond = PTHREAD_COND_INITIALIZER;
static pthread_t worker_thread;
static int owned, running, cancel_requested, frontend_ready, home_cancelled, profile_selected;
static char pending_selected_profile[AUTOLOAD_PROFILE_ID_MAX];
static char available_profile_ids[AUTOLOAD_MAX_PROFILES][AUTOLOAD_PROFILE_ID_MAX];
static size_t available_profile_count;
static long long countdown_end, entry_delay_end;
static AutoloadSnapshot status = {.state=AUTOLOAD_DISABLED, .remaining=-1, .remaining_ms=-1000,.entry_index=-1};

typedef struct { char key[MAX_ENTRY_TEXT + 1]; int delay_ms; } SequenceEntry;

static long long now_ms(void) {
    struct timespec time;
    clock_gettime(CLOCK_MONOTONIC, &time);
    return (long long)time.tv_sec * 1000 + time.tv_nsec / 1000000;
}
const char *pldmgr_autoload_state_name(AutoloadState state) {
    const char *names[] = {"disabled", "waiting", "selecting", "countdown", "executing", "done", "aborted", "failed"};
    return state >= AUTOLOAD_DISABLED && state <= AUTOLOAD_FAILED ? names[state] : "failed";
}
void pldmgr_autoload_get_snapshot(AutoloadSnapshot *out) {
    if (!out) return;
    pthread_mutex_lock(&state_mutex);
    *out = status;
    if (status.state == AUTOLOAD_COUNTDOWN) {
        out->remaining_ms = countdown_end - now_ms();
        if (out->remaining_ms < 0) out->remaining_ms = 0;
        out->remaining = (int)((out->remaining_ms + 999) / 1000);
    }
    if (status.state == AUTOLOAD_EXECUTING && entry_delay_end) {
        out->entry_remaining_ms = entry_delay_end - now_ms();
        if (out->entry_remaining_ms < 0) out->entry_remaining_ms = 0;
    }
    pthread_mutex_unlock(&state_mutex);
}
int pldmgr_autoload_get_remaining_seconds(void) {
    AutoloadSnapshot snapshot; pldmgr_autoload_get_snapshot(&snapshot); return snapshot.remaining;
}
long long pldmgr_autoload_get_remaining_ms(void) {
    AutoloadSnapshot snapshot; pldmgr_autoload_get_snapshot(&snapshot); return snapshot.remaining_ms;
}
void pldmgr_autoload_get_status(int *total, int *done, char *current) {
    AutoloadSnapshot snapshot; pldmgr_autoload_get_snapshot(&snapshot);
    if (total) *total=snapshot.total;
    if (done) *done=snapshot.done;
    if (current) memcpy(current, snapshot.current, sizeof(snapshot.current));
}
void pldmgr_autoload_frontend_ready(void) {
    pthread_mutex_lock(&state_mutex);
    frontend_ready=1;
    pthread_cond_broadcast(&state_cond);
    pthread_mutex_unlock(&state_mutex);
}
int pldmgr_autoload_select_profile(const char *profile_id) {
    if (!profile_id || !profile_id[0] || strlen(profile_id) >= AUTOLOAD_PROFILE_ID_MAX) return -1;
    pthread_mutex_lock(&state_mutex);
    int ok = 0;
    if (running && status.state == AUTOLOAD_SELECTING) {
        for (size_t i = 0; i < available_profile_count; i++) {
            if (!strcmp(available_profile_ids[i], profile_id)) {
                snprintf(pending_selected_profile, sizeof(pending_selected_profile), "%s", profile_id);
                profile_selected = 1;
                ok = 1;
                pthread_cond_broadcast(&state_cond);
                break;
            }
        }
    }
    pthread_mutex_unlock(&state_mutex);
    return ok ? 0 : -1;
}
static int cancelled(void *context) {
    (void)context;
    pthread_mutex_lock(&state_mutex);
    int result=cancel_requested;
    pthread_mutex_unlock(&state_mutex);
    return result;
}
/* Timed condition waits allow prompt stop without changing countdown deadlines. */
static int wait_until(long long end, int waiting_frontend) {
    pthread_mutex_lock(&state_mutex);
    while (!cancel_requested && !(waiting_frontend && frontend_ready) && now_ms() < end) {
        struct timespec wake;
        clock_gettime(CLOCK_REALTIME, &wake);
        wake.tv_nsec += 100000000;
        if (wake.tv_nsec >= 1000000000) { wake.tv_sec++; wake.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&state_cond, &state_mutex, &wake);
    }
    int result=cancel_requested;
    pthread_mutex_unlock(&state_mutex);
    return result;
}
/* Parse the exact sequence once. Counters and UI list derive from these entries,
 * not a second pass with different whitespace/delay rules or a newer file. */
static int parse_sequence_buf(char *text, size_t size, const char *sep,
                              SequenceEntry **out, size_t *count, char list[4096], int reject_comma) {
    *out=NULL; *count=0; list[0]=0;
    size_t capacity=1;
    for (size_t i=0;i<size;i++) if (text[i]==sep[0]) capacity++;
    SequenceEntry *entries=calloc(capacity, sizeof(*entries));
    if (!entries) return -1;
    char *save=NULL; size_t pos=0;
    for (char *line=strtok_r(text,sep,&save);line;line=strtok_r(NULL,sep,&save)) {
        while (*line && isspace((unsigned char)*line)) line++;
        char *end=line+strlen(line);
        while (end>line && isspace((unsigned char)end[-1])) *--end=0;
        size_t length=strlen(line);
        if (!length) continue;
        if (length > MAX_ENTRY_TEXT || strpbrk(line, reject_comma ? "\r," : "\r")) goto invalid;
        SequenceEntry *entry=&entries[*count];
        entry->delay_ms=-1;
        if (*line=='!') {
            if (length==1) goto invalid;
            long delay=0;
            for (const char *p=line+1;*p;p++) {
                if (*p<'0' || *p>'9' || delay > MAX_ENTRY_DELAY_MS/10) goto invalid;
                delay=delay*10+*p-'0';
                if (delay > MAX_ENTRY_DELAY_MS) goto invalid;
            }
            entry->delay_ms=(int)delay;
        }
        size_t needed=length+(pos?1:0);
        if (needed >= 4096-pos) goto invalid;
        if (pos) list[pos++]=',';
        memcpy(list+pos,line,length); pos+=length; list[pos]=0;
        memcpy(entry->key,line,length+1);
        (*count)++;
    }
    *out=entries; return 0;
invalid:
    free(entries); *count=0; list[0]=0; return -1;
}
static int read_sequence(SequenceEntry **out, size_t *count, char list[4096]) {
    *out=NULL; *count=0; list[0]=0;
    int fd=open(AUTOLOAD_CONFIG_PATH,O_RDONLY|O_NONBLOCK);
    if (fd<0) return errno==ENOENT ? 1 : -1;
    struct stat info;
    if (fstat(fd,&info) || !S_ISREG(info.st_mode) || info.st_size<0 || info.st_size>MAX_SEQUENCE_TEXT) {
        close(fd); return -1;
    }
    FILE *file=fdopen(fd,"rb");
    if (!file) { close(fd); return -1; }
    char text[MAX_SEQUENCE_TEXT+1];
    size_t size=fread(text,1,sizeof(text),file);
    int failed=ferror(file);
    if (fclose(file)) failed=1;
    if (failed || size>MAX_SEQUENCE_TEXT || memchr(text,0,size)) return -1;
    text[size]=0;
    return parse_sequence_buf(text, size, "\n", out, count, list, 1);
}
static int parse_sequence_csv(const char *csv, SequenceEntry **out, size_t *count, char list[4096]) {
    *out=NULL; *count=0; list[0]=0;
    if (!csv) return 0;
    size_t size=strlen(csv);
    if (size > MAX_SEQUENCE_TEXT) return -1;
    char text[MAX_SEQUENCE_TEXT+1];
    memcpy(text, csv, size+1);
    return parse_sequence_buf(text, size, ",", out, count, list, 0);
}
static void set_current(const char *key) {
    size_t length=strlen(key);
    if (length>=sizeof(status.current)) {
        length=sizeof(status.current)-1;
        while (length && ((unsigned char)key[length]&0xc0)==0x80) length--;
    }
    memcpy(status.current,key,length); status.current[length]=0;
}
static void finish(AutoloadState state) {
    pthread_mutex_lock(&state_mutex);
    if (entry_delay_end) {
        status.entry_remaining_ms=entry_delay_end-now_ms();
        if (status.entry_remaining_ms<0) status.entry_remaining_ms=0;
    }
    entry_delay_end=0;
    status.state=cancel_requested ? AUTOLOAD_ABORTED : state;
    status.remaining=status.state==AUTOLOAD_DONE ? 0 : -1;
    status.remaining_ms=(long long)status.remaining*1000;
    snprintf(status.current,sizeof(status.current),"%s",status.state==AUTOLOAD_DONE ? "DONE" : "");
    countdown_end=0;
    running=0;
    pthread_cond_broadcast(&state_cond);
    pthread_mutex_unlock(&state_mutex);
}
/* #145: after a fully successful autoload in the browser Payload Manager
 * opened itself, optionally go to the home screen (the system then closes
 * the browser). Runs after finish() so the results stay visible meanwhile.
 * Dismissing the results (autoload reset) or shutting down cancels it. */
static void return_home_after_success(const PldmgrConfig *cfg) {
    pthread_mutex_lock(&state_mutex);
    int clean=status.state==AUTOLOAD_DONE && !status.failed && !status.skipped;
    pthread_mutex_unlock(&state_mutex);
    if (!clean || !cfg->auto_browser_open || !cfg->autoload_return_home) return;
    pldmgr_log("[Autoload] Returning to the home screen shortly...\n");
    long long end=now_ms()+PLDMGR_RETURN_HOME_DELAY_MS;
    pthread_mutex_lock(&state_mutex);
    while (!home_cancelled && now_ms()<end) {
        struct timespec wake;
        clock_gettime(CLOCK_REALTIME, &wake);
        wake.tv_nsec += 100000000;
        if (wake.tv_nsec >= 1000000000) { wake.tv_sec++; wake.tv_nsec -= 1000000000; }
        pthread_cond_timedwait(&state_cond, &state_mutex, &wake);
    }
    int stop=home_cancelled;
    pthread_mutex_unlock(&state_mutex);
    PldmgrConfig latest; config_read(&latest);
    if (stop || !latest.autoload_return_home) { pldmgr_log("[Autoload] Return to home screen cancelled.\n"); return; }
    if (!ps5_browser_running()) { pldmgr_log("[Autoload] Browser is not open; staying put.\n"); return; }
    if (!ps5_return_to_home()) pldmgr_log("[Autoload] Returned to the home screen.\n");
}
static void *autoload_worker(void *argument) {
    (void)argument;
    SequenceEntry *entries=NULL; size_t count=0;
    char list[4096]={0};
    PldmgrConfig cfg; config_read(&cfg);
    if (!cfg.autoload_enabled) { finish(AUTOLOAD_DISABLED); return NULL; }
    AutoloadProfiles *profiles=calloc(1,sizeof(*profiles));
    if (!profiles) { finish(AUTOLOAD_FAILED); return NULL; }
    if (config_load_autoload_profiles(profiles)!=0) {
        free(profiles);
        pldmgr_log("[Autoload] Invalid or unreadable profiles; no payloads launched.\n");
        finish(AUTOLOAD_FAILED); return NULL;
    }
    if (profiles->count==0) {
        free(profiles);
        finish(AUTOLOAD_DISABLED); return NULL;
    }

    int multi_profile = profiles->count > 1;
    if (multi_profile) {
        size_t default_idx = 0;
        if (profiles->last_profile[0]) {
            for (size_t i=0;i<profiles->count;i++) {
                if (!strcmp(profiles->items[i].id, profiles->last_profile)) { default_idx = i; break; }
            }
        }
        pthread_mutex_lock(&state_mutex);
        available_profile_count = profiles->count;
        for (size_t i=0;i<profiles->count;i++) {
            snprintf(available_profile_ids[i], sizeof(available_profile_ids[i]), "%s", profiles->items[i].id);
        }
        profile_selected = 0;
        pending_selected_profile[0] = '\0';
        status.delay = cfg.autoload_delay;
        status.scan_usb_payloads = cfg.scan_usb_payloads;
        snprintf(status.active_profile, sizeof(status.active_profile), "%s", profiles->items[default_idx].id);
        snprintf(status.active_profile_name, sizeof(status.active_profile_name), "%s", profiles->items[default_idx].name);
        snprintf(status.list, sizeof(status.list), "%s", profiles->items[default_idx].list);
        status.state = AUTOLOAD_SELECTING;
        status.remaining = 0;
        status.remaining_ms = 0;
        pthread_cond_broadcast(&state_cond);
        pthread_mutex_unlock(&state_mutex);

        if (!cfg.auto_browser_open && !pldmgr_server_is_active()) {
            char ip[64];
            if (pldmgr_get_local_ip(ip,sizeof(ip))!=0) strcpy(ip,"0.0.0.0");
            pldmgr_notify("Payload Manager Running\nhttp://%s:%d\nSelect Autoload Profile",ip,MENU_PORT);
        }
        pldmgr_log("[Autoload] Multiple profiles configured (%zu); waiting for selection (default: %s)...\n",
                   profiles->count, profiles->items[default_idx].name);

        char chosen_id[AUTOLOAD_PROFILE_ID_MAX] = {0};
        pthread_mutex_lock(&state_mutex);
        while (!cancel_requested && !profile_selected) {
            pthread_cond_wait(&state_cond, &state_mutex);
        }
        int aborted = cancel_requested;
        if (profile_selected) {
            snprintf(chosen_id, sizeof(chosen_id), "%s", pending_selected_profile);
        }
        available_profile_count = 0;
        pthread_mutex_unlock(&state_mutex);

        if (aborted) { free(profiles); goto aborted; }

        const AutoloadProfile *chosen = NULL;
        for (size_t i=0;i<profiles->count;i++) {
            if (!strcmp(profiles->items[i].id, chosen_id)) { chosen = &profiles->items[i]; break; }
        }
        if (!chosen) { free(profiles); finish(AUTOLOAD_FAILED); return NULL; }

        if (config_set_last_autoload_profile(chosen->id) != 0) {
            pldmgr_log("[Autoload] Warning: Failed to save last selected profile '%s'.\n", chosen->id);
        }

        int parsed = parse_sequence_csv(chosen->list, &entries, &count, list);
        if (parsed) {
            free(profiles);
            pldmgr_log("[Autoload] Invalid or unreadable sequence in profile '%s'; no payloads launched.\n", chosen->name);
            finish(AUTOLOAD_FAILED); return NULL;
        }
        pldmgr_log("[Autoload] Selected profile: %s (%s)\n", chosen->name, chosen->id);
        pthread_mutex_lock(&state_mutex);
        snprintf(status.active_profile, sizeof(status.active_profile), "%s", chosen->id);
        snprintf(status.active_profile_name, sizeof(status.active_profile_name), "%s", chosen->name);
        memset(status.outcomes, 0, sizeof(status.outcomes));
        status.total = 0; status.done = 0; status.successful = 0; status.failed = 0; status.skipped = 0;
        status.delay = cfg.autoload_delay;
        status.scan_usb_payloads = cfg.scan_usb_payloads;
        memcpy(status.list, list, sizeof(list));
        for (size_t i=0;i<count;i++) if (entries[i].delay_ms<0) status.outcomes[status.total++]='p';
        status.state = AUTOLOAD_WAITING;
        status.remaining = cfg.autoload_delay;
        status.remaining_ms = (long long)cfg.autoload_delay * 1000;
        pthread_mutex_unlock(&state_mutex);
        free(profiles);
    } else {
        int parsed = profiles->has_profiles_file
            ? parse_sequence_csv(profiles->items[0].list, &entries, &count, list)
            : read_sequence(&entries, &count, list);
        if (parsed) {
            free(profiles);
            if (parsed<0) pldmgr_log("[Autoload] Invalid or unreadable sequence; no payloads launched.\n");
            finish(parsed>0 ? AUTOLOAD_DISABLED : AUTOLOAD_FAILED); return NULL;
        }
        pthread_mutex_lock(&state_mutex);
        snprintf(status.active_profile, sizeof(status.active_profile), "%s", profiles->items[0].id);
        snprintf(status.active_profile_name, sizeof(status.active_profile_name), "%s", profiles->items[0].name);
        status.delay=cfg.autoload_delay;
        status.scan_usb_payloads=cfg.scan_usb_payloads;
        memcpy(status.list,list,sizeof(list));
        for (size_t i=0;i<count;i++) if (entries[i].delay_ms<0) status.outcomes[status.total++]='p';
        status.state=AUTOLOAD_WAITING;
        status.remaining=cfg.autoload_delay;
        status.remaining_ms=(long long)cfg.autoload_delay*1000;
        pthread_mutex_unlock(&state_mutex);
        free(profiles);
        if (cfg.auto_browser_open) {
            pldmgr_log("[Autoload] Browser Mode: Waiting for frontend connection...\n");
            if (wait_until(now_ms()+PLDMGR_FRONTEND_WAIT_MS,1)) goto aborted;
        }
    }
    if (cancelled(NULL)) goto aborted;
    pthread_mutex_lock(&state_mutex);
    status.state=AUTOLOAD_COUNTDOWN;
    countdown_end=now_ms()+(long long)cfg.autoload_delay*1000;
    long long end=countdown_end;
    pthread_mutex_unlock(&state_mutex);

    /* Preserve the existing PS-button mode, prompt/drain ordering and per-read
     * matching. The user explicitly withdrew the separate detection changes. */
    int klog_fd=-1;
    if (cfg.autoload_delay>0 && !cfg.auto_browser_open) {
        if (!pldmgr_server_is_active()) {
            char ip[64];
            if (pldmgr_get_local_ip(ip,sizeof(ip))!=0) strcpy(ip,"0.0.0.0");
            pldmgr_notify("Payload Manager Running\nhttp://%s:%d",ip,MENU_PORT);
            pldmgr_notify("Autoloading in %ds\nPress PS Button to Abort",cfg.autoload_delay);
        }
        klog_fd=open("/dev/klog",O_RDONLY|O_NONBLOCK);
        if (klog_fd>=0) {
            char flush[4096];
            while (read(klog_fd,flush,sizeof(flush))>0) {
                if (cancelled(NULL)) { close(klog_fd); goto aborted; }
            }
        }
        pldmgr_log("[Autoload] Fallback Mode: Starting %ds countdown (PS Button active)...\n",cfg.autoload_delay);
    } else if (cfg.autoload_delay>0) {
        pldmgr_log("[Autoload] Browser Mode: Starting %ds countdown...\n",cfg.autoload_delay);
    }
    while (now_ms()<end) {
        if (cancelled(NULL)) { if(klog_fd>=0)close(klog_fd); goto aborted; }
        if (klog_fd>=0) {
            char log[2048]; ssize_t n=read(klog_fd,log,sizeof(log)-1);
            if (n>0) {
                log[n]=0;
                if (strstr(log,"onPSButtonPressed")) {
                    pldmgr_log("[Autoload] ABORTED via PS Button.\n");
                    pldmgr_notify("Autoload Aborted");
                    pldmgr_autoload_abort(); close(klog_fd); goto aborted;
                }
            }
        }
        long long tick=now_ms()+100;
        if (tick>end) tick=end;
        if (wait_until(tick,0)) { if(klog_fd>=0)close(klog_fd); goto aborted; }
    }
    if (klog_fd>=0) close(klog_fd);
    if (cancelled(NULL)) goto aborted;
    pthread_mutex_lock(&state_mutex);
    status.state=AUTOLOAD_EXECUTING; status.remaining=0; status.remaining_ms=0; countdown_end=0;
    pthread_mutex_unlock(&state_mutex);
    pldmgr_log("[Autoload] Starting sequence...\n");
    int payload_index=0;
    for (size_t i=0;i<count;i++) {
        if (cancelled(NULL)) goto aborted;
        SequenceEntry *entry=&entries[i];
        if (entry->delay_ms>=0) {
            long long deadline=now_ms()+entry->delay_ms;
            pthread_mutex_lock(&state_mutex);
            status.entry_index=(int)i;
            status.entry_duration_ms=entry->delay_ms;
            status.entry_remaining_ms=entry->delay_ms;
            entry_delay_end=deadline;
            snprintf(status.current,sizeof(status.current),"DELAY");
            pthread_mutex_unlock(&state_mutex);
            if (wait_until(deadline,0)) goto aborted;
            pthread_mutex_lock(&state_mutex);
            status.entry_remaining_ms=0; entry_delay_end=0;
            pthread_mutex_unlock(&state_mutex);
            continue;
        }
        pthread_mutex_lock(&state_mutex);
        status.entry_index=(int)i;
        status.entry_duration_ms=0; status.entry_remaining_ms=0; entry_delay_end=0;
        set_current(entry->key);
        pthread_mutex_unlock(&state_mutex);
        int skipped=0, failed=0;
        char path[512];
        if (is_pldmgr_name(entry->key)) skipped=1;
        else if (slot_resolve(entry->key,path,sizeof(path))) failed=1;
        else if (is_pldmgr_name(path)) skipped=1;
        else {
            pldmgr_log("[Autoload] Launching: %s\n",path);
            if (ps5_launch_elf_cancellable(path,cancelled,NULL)) failed=1;
        }
        if (skipped) pldmgr_log("[Autoload] Skipping self: %s\n",entry->key);
        if (failed) pldmgr_log("[Autoload] Missing, failed or cancelled payload: %s\n",entry->key);
        pthread_mutex_lock(&state_mutex);
        status.done++;
        status.outcomes[payload_index++]=skipped ? 'k' : failed ? 'f' : 's';
        status.skipped+=skipped;
        status.failed+=failed;
        status.successful+=!skipped && !failed;
        pthread_mutex_unlock(&state_mutex);
        if (cancelled(NULL)) goto aborted;
        if (wait_until(now_ms()+500,0)) goto aborted;
    }
    free(entries); finish(AUTOLOAD_DONE);
    pldmgr_log("[Autoload] Sequence complete.\n");
    return_home_after_success(&cfg);
    return NULL;
aborted:
    free(entries); finish(AUTOLOAD_ABORTED);
    pldmgr_log("[Autoload] Sequence aborted.\n"); return NULL;
}
int pldmgr_autoload_start(void) {
    pthread_mutex_lock(&lifecycle_mutex);
    if (owned) { pthread_mutex_unlock(&lifecycle_mutex); return 0; }
    pthread_mutex_lock(&state_mutex);
    status=(AutoloadSnapshot){.state=AUTOLOAD_WAITING,.remaining=-1,.remaining_ms=-1000,.entry_index=-1};
    cancel_requested=0; frontend_ready=0; home_cancelled=0; profile_selected=0; pending_selected_profile[0]=0; available_profile_count=0; countdown_end=0; entry_delay_end=0; running=1;
    int result=pthread_create(&worker_thread,NULL,autoload_worker,NULL);
    if (result) { running=0;status.state=AUTOLOAD_FAILED; }
    else owned=1;
    pthread_mutex_unlock(&state_mutex);
    pthread_mutex_unlock(&lifecycle_mutex);
    if (result) pldmgr_log("[Autoload] Failed to create worker: %s\n",strerror(result));
    return result ? -1 : 0;
}
void pldmgr_autoload_abort(void) {
    pthread_mutex_lock(&state_mutex);
    if (running) { cancel_requested=1; pthread_cond_broadcast(&state_cond); }
    pthread_mutex_unlock(&state_mutex);
}
void pldmgr_autoload_stop(void) {
    pthread_mutex_lock(&lifecycle_mutex);
    if (owned) {
        pldmgr_autoload_abort();
        pthread_mutex_lock(&state_mutex);
        home_cancelled=1; pthread_cond_broadcast(&state_cond);
        pthread_mutex_unlock(&state_mutex);
        pthread_join(worker_thread,NULL);
        owned=0;
    }
    pthread_mutex_unlock(&lifecycle_mutex);
}
void pldmgr_autoload_reset(void) {
    pthread_mutex_lock(&state_mutex);
    if (!running) {
        status=(AutoloadSnapshot){.state=AUTOLOAD_DISABLED,.remaining=-1,.remaining_ms=-1000,.entry_index=-1};
        countdown_end=0; entry_delay_end=0;
        home_cancelled=1; pthread_cond_broadcast(&state_cond);
    }
    pthread_mutex_unlock(&state_mutex);
}
int pldmgr_autoload_update_config_entry(const char *old_key,const char *new_key) {
    int r1=config_update_list_entry(AUTOLOAD_CONFIG_PATH,old_key,new_key);
    int r2=config_update_autoload_profiles_entry(old_key,new_key);
    if (r1 || r2) pldmgr_log("[Autoload] Failed to update entry: %s\n",old_key ? old_key : "");
    return (r1 || r2) ? -1 : 0;
}
