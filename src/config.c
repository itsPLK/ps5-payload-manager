#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <unistd.h>
#include "config.h"
#include "pldmgr.h"
#include "json_helpers.h"
#include "utils.h"

/* Covers read/modify/write across settings, favorites and autoload edits.
 * Never call loader/autoload callbacks with this lock held. */
static pthread_mutex_t config_mutex = PTHREAD_MUTEX_INITIALIZER;
#define LIST_CAPACITY 4096
#define CONFIG_LIMIT (64 * 1024)

static const char *setting_keys[] = {"AUTOLOAD_ENABLED", "AUTO_BROWSER_OPEN",
    "AUTOLOAD_DELAY", "SCAN_USB_PAYLOADS", "AUTO_INSTALL_APP", "MULTI_SOURCES_ENABLED", "KILL_DISC_PLAYER_ON_STARTUP", "SHOW_DASHBOARD_ICONS", "AUTOLOAD_RETURN_TO_DASHBOARD", "AUTOLOAD_RETURN_HOME", "PAYLOAD_API_ENABLED"};
enum { SETTING_COUNT = sizeof(setting_keys) / sizeof(setting_keys[0]),
    AUTOLOAD_LIST_INDEX = SETTING_COUNT,
    FAVORITES_INDEX = SETTING_COUNT + 1,
    AUTOLOAD_PROFILES_INDEX = SETTING_COUNT + 2,
    LAST_AUTOLOAD_PROFILE_INDEX = SETTING_COUNT + 3 };

static void defaults(PldmgrConfig *cfg) {
    *cfg = (PldmgrConfig){.auto_browser_open=1, .autoload_delay=5, .auto_install_app=1, .kill_disc_player=1, .show_dashboard_icons=1, .payload_api_enabled=1};
}
static int read_config(PldmgrConfig *cfg) {
    defaults(cfg);
    char *text = NULL; size_t size = 0;
    if (read_file_text(PLDMGR_CONFIG_PATH, &text, &size)) return errno == ENOENT ? 0 : -1;
    if (size > CONFIG_LIMIT || memchr(text, 0, size)) { free(text); return -1; }
    char *save = NULL;
    for (char *line = strtok_r(text, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
        char *equal = strchr(line, '=');
        if (!equal) continue;
        *equal++ = 0;
        char *end; errno = 0;
        long value = strtol(equal, &end, 10);
        if (errno || *end || end == equal) continue;
        if (!strcmp(line, "LAST_REPOSITORY_UPDATE")) { if (value >= 0) cfg->last_repository_update = value; continue; }
        int *fields[] = {&cfg->autoload_enabled, &cfg->auto_browser_open, &cfg->autoload_delay,
            &cfg->scan_usb_payloads, &cfg->auto_install_app, &cfg->multi_sources_enabled, &cfg->kill_disc_player, &cfg->show_dashboard_icons, &cfg->autoload_return_to_dashboard, &cfg->autoload_return_home, &cfg->payload_api_enabled};
        for (size_t i = 0; i < SETTING_COUNT; i++) if (!strcmp(line, setting_keys[i])) {
            if (i == 2 ? value >= 0 && value <= 3600 : value == 0 || value == 1) *fields[i] = (int)value;
        }
    }
    free(text); return 0;
}
void config_read(PldmgrConfig *cfg) { if (cfg) read_config(cfg); }
static int write_config(const PldmgrConfig *cfg) {
    char text[512];
    int length = snprintf(text, sizeof(text),
        "AUTOLOAD_ENABLED=%d\nLAST_REPOSITORY_UPDATE=%ld\nAUTO_BROWSER_OPEN=%d\n"
        "AUTOLOAD_DELAY=%d\nSCAN_USB_PAYLOADS=%d\nAUTO_INSTALL_APP=%d\nMULTI_SOURCES_ENABLED=%d\nKILL_DISC_PLAYER_ON_STARTUP=%d\nSHOW_DASHBOARD_ICONS=%d\nAUTOLOAD_RETURN_TO_DASHBOARD=%d\nAUTOLOAD_RETURN_HOME=%d\nPAYLOAD_API_ENABLED=%d\n",
        !!cfg->autoload_enabled, cfg->last_repository_update, !!cfg->auto_browser_open,
        cfg->autoload_delay, !!cfg->scan_usb_payloads, !!cfg->auto_install_app, !!cfg->multi_sources_enabled, !!cfg->kill_disc_player, !!cfg->show_dashboard_icons, !!cfg->autoload_return_to_dashboard, !!cfg->autoload_return_home, !!cfg->payload_api_enabled);
    if (length < 0 || (size_t)length >= sizeof(text) || ensure_dir_recursive(BASE_DATA_DIR)) return -1;
    char *old = NULL; size_t size = 0;
    if (read_file_text(PLDMGR_CONFIG_PATH, &old, &size) && errno != ENOENT) return -1;
    if (size > CONFIG_LIMIT || (old && memchr(old, 0, size))) { free(old); return -1; }
    char *complete = malloc((size_t)length + size + 2);
    if (!complete) { free(old); return -1; }
    memcpy(complete, text, (size_t)length);
    size_t pos = (size_t)length;
    const char *line = old;
    while (line && line < old + size) {
        const char *end = memchr(line, '\n', (size_t)(old + size - line));
        if (!end) end = old + size;
        size_t n = (size_t)(end - line);
        int known = n >= 23 && !memcmp(line, "LAST_REPOSITORY_UPDATE=", 23);
        for (size_t i = 0; i < SETTING_COUNT; i++) {
            size_t k = strlen(setting_keys[i]);
            if (n > k && !memcmp(line, setting_keys[i], k) && line[k] == '=') known = 1;
        }
        if (!known) { memcpy(complete + pos, line, n); pos += n; complete[pos++] = '\n'; }
        line = end < old + size ? end + 1 : old + size;
    }
    int result = pos > CONFIG_LIMIT ? -1 : write_file_text(PLDMGR_CONFIG_PATH, complete, pos);
    free(complete); free(old); return result;
}
int config_write(const PldmgrConfig *cfg) {
    if (!cfg || cfg->autoload_delay < 0 || cfg->autoload_delay > 3600 || cfg->last_repository_update < 0) return -1;
    pthread_mutex_lock(&config_mutex);
    int result = write_config(cfg);
    pthread_mutex_unlock(&config_mutex); return result;
}
int config_read_bool(const char *key, int default_val) {
    if (!key) return default_val;
    char *text = NULL; size_t size = 0;
    if (read_file_text(PLDMGR_CONFIG_PATH, &text, &size)) return default_val;
    int result = default_val;
    if (size <= CONFIG_LIMIT && !memchr(text, 0, size)) {
        char *save = NULL;
        for (char *line = strtok_r(text, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
            size_t length = strlen(key);
            if (strlen(line) > length && !strncmp(line, key, length) && line[length] == '=') {
                if (!strcmp(line + length + 1, "0")) result = 0;
                else if (!strcmp(line + length + 1, "1")) result = 1;
                break;
            }
        }
    }
    free(text); return result;
}
int config_upsert_value(const char *key, const char *value) {
    if (!key || !key[0] || !value || strlen(key) > 255 || strlen(value) > CONFIG_LIMIT ||
        strpbrk(key, "=\r\n") || strpbrk(value, "\r\n")) return -1;
    pthread_mutex_lock(&config_mutex);
    char *old = NULL; size_t size = 0;
    int result = -1;
    if (read_file_text(PLDMGR_CONFIG_PATH, &old, &size) && errno != ENOENT) goto done;
    if (size > CONFIG_LIMIT || (old && memchr(old, 0, size))) goto done;
    size_t capacity = size + strlen(key) + strlen(value) + 4;
    char *text = malloc(capacity);
    if (!text) goto done;
    size_t pos = 0;
    /* Preserve unrelated and unknown keys without fixed-line truncation. */
    const char *line = old;
    while (line && line < old + size) {
        const char *end = memchr(line, '\n', (size_t)(old + size - line));
        if (!end) end = old + size;
        size_t n = (size_t)(end - line), key_size = strlen(key);
        if (!(n > key_size && !memcmp(line, key, key_size) && line[key_size] == '=')) {
            memcpy(text + pos, line, n); pos += n; text[pos++] = '\n';
        }
        line = end < old + size ? end + 1 : old + size;
    }
    int count = snprintf(text + pos, capacity - pos, "%s=%s\n", key, value);
    if (count >= 0 && (size_t)count < capacity - pos && !ensure_dir_recursive(BASE_DATA_DIR))
        result = write_file_text(PLDMGR_CONFIG_PATH, text, pos + (size_t)count);
    free(text);
done:
    free(old); pthread_mutex_unlock(&config_mutex); return result;
}
int config_read_last_update(long *out_ts) {
    if (!out_ts) return -1;
    PldmgrConfig cfg; int result = read_config(&cfg); *out_ts = cfg.last_repository_update; return result;
}
int config_write_last_update(long ts) {
    if (ts < 0) return -1;
    char value[64]; snprintf(value, sizeof(value), "%ld", ts);
    return config_upsert_value("LAST_REPOSITORY_UPDATE", value);
}

/* CSV is a legacy wire format; commas separate entries, never occur inside one.
 * Newlines/control characters cannot be represented safely in line files. */
static int csv_lines(const char *csv, char *out, size_t capacity) {
    size_t pos = 0;
    if (!csv) csv = "";
    const char *start = csv;
    while (*start) {
        const char *end = strchr(start, ','); if (!end) end = start + strlen(start);
        const char *next = *end ? end + 1 : end;
        while (start < end && (*start == ' ' || *start == '\t')) start++;
        while (end > start && (end[-1] == ' ' || end[-1] == '\t')) end--;
        size_t length = (size_t)(end - start);
        for (const char *p = start; p < end; p++) if ((unsigned char)*p < 32 || *p == 127) return -1;
        if (length) {
            if (length + 1 >= capacity - pos) return -1;
            memcpy(out + pos, start, length); pos += length; out[pos++] = '\n';
        }
        start = next;
    }
    out[pos] = 0; return 0;
}
static int save_csv(const char *path, const char *csv) {
    char lines[LIST_CAPACITY];
    if (csv_lines(csv, lines, sizeof(lines)) || ensure_dir_recursive(BASE_DATA_DIR)) return -1;
    return write_file_text(path, lines, strlen(lines));
}
static int csv_normalize(const char *csv, char *out, size_t capacity) {
    char lines[LIST_CAPACITY];
    if (!out || !capacity || csv_lines(csv, lines, sizeof(lines))) return -1;
    size_t pos = 0;
    char *save = NULL;
    for (char *line = strtok_r(lines, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        size_t len = strlen(line);
        if (!len) continue;
        size_t needed = len + (pos ? 1 : 0);
        if (needed >= capacity - pos) return -1;
        if (pos) out[pos++] = ',';
        memcpy(out + pos, line, len);
        pos += len;
    }
    out[pos] = '\0';
    return 0;
}
static int valid_profile_id(const char *id) {
    if (!id || !id[0]) return 0;
    size_t len = strlen(id);
    if (len >= AUTOLOAD_PROFILE_ID_MAX) return 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)id[i];
        if (!(isalnum(c) || c == '.' || c == '_' || c == '-')) return 0;
    }
    return 1;
}
static int valid_profile_name(const char *name) {
    if (!name || !name[0]) return 0;
    size_t len = strlen(name);
    if (len >= AUTOLOAD_PROFILE_NAME_MAX) return 0;
    int has_nonspace = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 32 || c == 127) return 0;
        if (!isspace(c)) has_nonspace = 1;
    }
    return has_nonspace;
}
static int read_csv_file(const char *path, char *out, size_t capacity, int *out_exists) {
    if (!out || !capacity) return -1;
    out[0] = '\0';
    if (out_exists) *out_exists = 0;
    char *text = NULL; size_t size = 0;
    if (read_file_text(path, &text, &size)) return errno == ENOENT ? 0 : -1;
    if (out_exists) *out_exists = 1;
    if (size >= capacity || memchr(text, 0, size)) { free(text); return -1; }
    size_t pos = 0; char *save = NULL;
    for (char *line = strtok_r(text, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
        while (*line && isspace((unsigned char)*line)) line++;
        char *end = line + strlen(line);
        while (end > line && isspace((unsigned char)end[-1])) *--end = '\0';
        size_t len = (size_t)(end - line);
        if (!len) continue;
        size_t needed = len + (pos ? 1 : 0);
        if (needed >= capacity - pos) { free(text); out[0] = '\0'; return -1; }
        if (pos) out[pos++] = ',';
        memcpy(out + pos, line, len);
        pos += len;
    }
    out[pos] = '\0';
    free(text);
    return 0;
}

typedef struct {
    AutoloadProfile profile;
    unsigned seen;
} ProfileParseCtx;

static int profile_member(const char *key, const char *start, const char *end, void *context) {
    ProfileParseCtx *ctx = context;
    if (!strcmp(key, "id")) {
        if (ctx->seen & 1u) return -1;
        ctx->seen |= 1u;
        if (json_decode_string(start, end, ctx->profile.id, sizeof(ctx->profile.id))) return -1;
        return valid_profile_id(ctx->profile.id) ? 0 : -1;
    }
    if (!strcmp(key, "name")) {
        if (ctx->seen & 2u) return -1;
        ctx->seen |= 2u;
        if (json_decode_string(start, end, ctx->profile.name, sizeof(ctx->profile.name))) return -1;
        return valid_profile_name(ctx->profile.name) ? 0 : -1;
    }
    if (!strcmp(key, "list")) {
        if (ctx->seen & 4u) return -1;
        ctx->seen |= 4u;
        char raw[AUTOLOAD_LIST_CAPACITY];
        if (json_decode_string(start, end, raw, sizeof(raw))) return -1;
        return csv_normalize(raw, ctx->profile.list, sizeof(ctx->profile.list));
    }
    return 0;
}

static int profile_array_item(const char *start, const char *end, void *context) {
    AutoloadProfiles *profiles = context;
    if (profiles->count >= AUTOLOAD_MAX_PROFILES) return -1;
    ProfileParseCtx ctx = {0};
    if (json_visit_object(start, end, profile_member, &ctx)) return -1;
    if ((ctx.seen & 3u) != 3u) return -1; /* id and name are required */
    for (size_t i = 0; i < profiles->count; i++) {
        if (!strcmp(profiles->items[i].id, ctx.profile.id)) return -1;
    }
    profiles->items[profiles->count++] = ctx.profile;
    return 0;
}

typedef struct {
    AutoloadProfiles *profiles;
    unsigned seen;
} ProfilesFileCtx;

static int profiles_file_member(const char *key, const char *start, const char *end, void *context) {
    ProfilesFileCtx *ctx = context;
    if (!strcmp(key, "last_profile")) {
        if (ctx->seen & 1u) return -1;
        ctx->seen |= 1u;
        if (json_decode_string(start, end, ctx->profiles->last_profile, sizeof(ctx->profiles->last_profile))) return -1;
        return (!ctx->profiles->last_profile[0] || valid_profile_id(ctx->profiles->last_profile)) ? 0 : -1;
    }
    if (!strcmp(key, "profiles")) {
        if (ctx->seen & 2u) return -1;
        ctx->seen |= 2u;
        return json_visit_array(start, end, profile_array_item, ctx->profiles);
    }
    return 0;
}

static int resolve_active_profile_index(const AutoloadProfiles *p) {
    if (!p || p->count == 0) return -1;
    if (p->last_profile[0]) {
        for (size_t i = 0; i < p->count; i++) {
            if (!strcmp(p->items[i].id, p->last_profile)) return (int)i;
        }
    }
    return 0;
}

static int load_autoload_profiles_unlocked(AutoloadProfiles *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    char *text = NULL; size_t size = 0;
    if (read_file_text(AUTOLOAD_PROFILES_PATH, &text, &size) == 0) {
        if (size > 512 * 1024 || memchr(text, 0, size)) { free(text); return -1; }
        ProfilesFileCtx ctx = { .profiles = out, .seen = 0 };
        int rc = json_visit_object(text, text + size, profiles_file_member, &ctx);
        free(text);
        if (rc || !(ctx.seen & 2u)) { memset(out, 0, sizeof(*out)); return -1; }
        out->has_profiles_file = 1;
        if (out->count > 0 && resolve_active_profile_index(out) >= 0) {
            int active = resolve_active_profile_index(out);
            if (!out->last_profile[0] || strcmp(out->last_profile, out->items[active].id) != 0) {
                snprintf(out->last_profile, sizeof(out->last_profile), "%s", out->items[active].id);
            }
        } else {
            out->last_profile[0] = '\0';
        }
        return 0;
    }
    if (errno != ENOENT) return -1;

    int legacy_exists = 0;
    char legacy_list[AUTOLOAD_LIST_CAPACITY] = {0};
    if (read_csv_file(AUTOLOAD_CONFIG_PATH, legacy_list, sizeof(legacy_list), &legacy_exists) != 0) return -1;
    if (legacy_exists) {
        snprintf(out->items[0].id, sizeof(out->items[0].id), "default");
        snprintf(out->items[0].name, sizeof(out->items[0].name), "Default");
        snprintf(out->items[0].list, sizeof(out->items[0].list), "%s", legacy_list);
        snprintf(out->last_profile, sizeof(out->last_profile), "default");
        out->count = 1;
    }
    return 0;
}

static int write_autoload_profiles_file_unlocked(const AutoloadProfiles *profiles) {
    if (!profiles || profiles->count > AUTOLOAD_MAX_PROFILES) return -1;
    if (ensure_dir_recursive(BASE_DATA_DIR)) return -1;
    size_t cap = 512 * 1024;
    char *buf = malloc(cap);
    if (!buf) return -1;
    JsonListBuilder jb = { buf, cap, 0, 1, 0 };
    char last_e[6 * AUTOLOAD_PROFILE_ID_MAX];
    const char *last_id = profiles->last_profile;
    int active = resolve_active_profile_index(profiles);
    if (active >= 0 && (!last_id[0] || strcmp(last_id, profiles->items[active].id) != 0)) {
        last_id = profiles->items[active].id;
    } else if (active < 0) {
        last_id = "";
    }
    json_escape_checked(&jb, last_id, last_e, sizeof(last_e));
    json_append(&jb, "{\"last_profile\":\"%s\",\"profiles\":[", last_e);
    for (size_t i = 0; i < profiles->count && !jb.error; i++) {
        char *id_e = malloc(6 * AUTOLOAD_PROFILE_ID_MAX);
        char *name_e = malloc(6 * AUTOLOAD_PROFILE_NAME_MAX);
        char *list_e = malloc(6 * AUTOLOAD_LIST_CAPACITY);
        if (!id_e || !name_e || !list_e) {
            free(id_e); free(name_e); free(list_e);
            free(buf); return -1;
        }
        if (pldmgr_json_escape(profiles->items[i].id, id_e, 6 * AUTOLOAD_PROFILE_ID_MAX) ||
            pldmgr_json_escape(profiles->items[i].name, name_e, 6 * AUTOLOAD_PROFILE_NAME_MAX) ||
            pldmgr_json_escape(profiles->items[i].list, list_e, 6 * AUTOLOAD_LIST_CAPACITY)) {
            free(id_e); free(name_e); free(list_e);
            free(buf); return -1;
        }
        json_append(&jb, "%s{\"id\":\"%s\",\"name\":\"%s\",\"list\":\"%s\"}",
                    i ? "," : "", id_e, name_e, list_e);
        free(id_e); free(name_e); free(list_e);
    }
    json_append(&jb, "]}");
    int rc = jb.error ? -1 : write_file_text(AUTOLOAD_PROFILES_PATH, jb.buf, jb.pos);
    free(buf);
    return rc;
}

static int save_autoload_profiles_and_sync_unlocked(const AutoloadProfiles *profiles) {
    if (write_autoload_profiles_file_unlocked(profiles) != 0) return -1;
    int active = resolve_active_profile_index(profiles);
    const char *active_list = active >= 0 ? profiles->items[active].list : "";
    return save_csv(AUTOLOAD_CONFIG_PATH, active_list);
}

int config_load_autoload_profiles(AutoloadProfiles *out) {
    if (!out) return -1;
    pthread_mutex_lock(&config_mutex);
    int rc = load_autoload_profiles_unlocked(out);
    pthread_mutex_unlock(&config_mutex);
    return rc;
}

int config_save_autoload_profiles(const AutoloadProfiles *profiles) {
    if (!profiles || profiles->count > AUTOLOAD_MAX_PROFILES) return -1;
    for (size_t i = 0; i < profiles->count; i++) {
        if (!valid_profile_id(profiles->items[i].id) || !valid_profile_name(profiles->items[i].name)) return -1;
        for (size_t j = 0; j < i; j++) {
            if (!strcmp(profiles->items[i].id, profiles->items[j].id)) return -1;
        }
        char lines[LIST_CAPACITY];
        if (csv_lines(profiles->items[i].list, lines, sizeof(lines))) return -1;
    }
    pthread_mutex_lock(&config_mutex);
    int rc = save_autoload_profiles_and_sync_unlocked(profiles);
    pthread_mutex_unlock(&config_mutex);
    return rc;
}

int config_set_last_autoload_profile(const char *profile_id) {
    if (!valid_profile_id(profile_id)) return -1;
    pthread_mutex_lock(&config_mutex);
    AutoloadProfiles *profiles = calloc(1, sizeof(*profiles));
    if (!profiles) { pthread_mutex_unlock(&config_mutex); return -1; }
    int rc = load_autoload_profiles_unlocked(profiles);
    if (rc == 0) {
        int found = 0;
        for (size_t i = 0; i < profiles->count; i++) {
            if (!strcmp(profiles->items[i].id, profile_id)) { found = 1; break; }
        }
        if (!found) rc = -1;
        else {
            snprintf(profiles->last_profile, sizeof(profiles->last_profile), "%s", profile_id);
            rc = save_autoload_profiles_and_sync_unlocked(profiles);
        }
    }
    free(profiles);
    pthread_mutex_unlock(&config_mutex);
    return rc;
}

int config_update_autoload_profiles_entry(const char *old_key, const char *new_key) {
    if (!old_key || !old_key[0] || strpbrk(old_key, ",\r\n") ||
        strlen(old_key) >= LIST_CAPACITY ||
        (new_key && (strlen(new_key) >= LIST_CAPACITY || strpbrk(new_key, ",\r\n")))) return -1;
    pthread_mutex_lock(&config_mutex);
    if (access(AUTOLOAD_PROFILES_PATH, F_OK) != 0) {
        int rc = errno == ENOENT ? 0 : -1;
        pthread_mutex_unlock(&config_mutex);
        return rc;
    }
    AutoloadProfiles *profiles = calloc(1, sizeof(*profiles));
    if (!profiles) { pthread_mutex_unlock(&config_mutex); return -1; }
    int rc = load_autoload_profiles_unlocked(profiles);
    int changed = 0;
    if (rc == 0) {
        for (size_t i = 0; i < profiles->count; i++) {
            char copy[AUTOLOAD_LIST_CAPACITY];
            snprintf(copy, sizeof(copy), "%s", profiles->items[i].list);
            char updated[AUTOLOAD_LIST_CAPACITY] = {0};
            size_t pos = 0;
            int item_changed = 0;
            char *save = NULL;
            for (char *tok = strtok_r(copy, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
                while (*tok && isspace((unsigned char)*tok)) tok++;
                char *end = tok + strlen(tok);
                while (end > tok && isspace((unsigned char)end[-1])) *--end = '\0';
                const char *emit = tok;
                if (!strcmp(tok, old_key)) {
                    item_changed = 1;
                    emit = new_key;
                }
                if (emit && *emit) {
                    size_t len = strlen(emit);
                    if (len + (pos ? 1 : 0) >= sizeof(updated) - pos) { rc = -1; break; }
                    if (pos) updated[pos++] = ',';
                    memcpy(updated + pos, emit, len);
                    pos += len;
                    updated[pos] = '\0';
                }
            }
            if (rc != 0) break;
            if (item_changed) {
                changed = 1;
                snprintf(profiles->items[i].list, sizeof(profiles->items[i].list), "%s", updated);
            }
        }
        if (rc == 0 && changed) {
            rc = write_autoload_profiles_file_unlocked(profiles);
        }
    }
    free(profiles);
    pthread_mutex_unlock(&config_mutex);
    return rc;
}

typedef struct {
    unsigned seen;
    int values[SETTING_COUNT];
    char autoload[LIST_CAPACITY];
    char favorites[LIST_CAPACITY];
    char last_profile[AUTOLOAD_PROFILE_ID_MAX];
    AutoloadProfiles *profiles;
} Update;
static int favorite_item(const char *start, const char *end, void *context) {
    Update *update = context;
    char item[LIST_CAPACITY];
    if (json_decode_string(start, end, item, sizeof(item)) || strchr(item, ',') || strpbrk(item, "\r\n")) return -1;
    size_t used = strlen(update->favorites), count = strlen(item);
    if (used + count + (used && count ? 1 : 0) >= sizeof(update->favorites)) return -1;
    if (count) { if (used) update->favorites[used++] = ','; memcpy(update->favorites + used, item, count + 1); }
    return 0;
}
static int update_member(const char *key, const char *start, const char *end, void *context) {
    Update *update = context;
    size_t index = 0;
    for (; index < SETTING_COUNT; index++) if (!strcmp(key, setting_keys[index])) break;
    if (index == SETTING_COUNT) {
        if (!strcmp(key, "AUTOLOAD_LIST")) index = AUTOLOAD_LIST_INDEX;
        else if (!strcmp(key, "FAVORITES")) index = FAVORITES_INDEX;
        else if (!strcmp(key, "AUTOLOAD_PROFILES")) index = AUTOLOAD_PROFILES_INDEX;
        else if (!strcmp(key, "LAST_AUTOLOAD_PROFILE")) index = LAST_AUTOLOAD_PROFILE_INDEX;
        else return 0; /* read-only/unknown fields */
    }
    unsigned bit = 1u << index;
    if (update->seen & bit) return -1;
    update->seen |= bit;
    size_t size = (size_t)(end - start);
    if (index == 2) {
        if (!size || size > 4) return -1;
        long value = 0;
        for (const char *p = start; p < end; p++) { if (*p < '0' || *p > '9') return -1; value = value * 10 + *p - '0'; }
        if (value > 3600) return -1;
        update->values[index] = (int)value;
    } else if (index < SETTING_COUNT) {
        if (size == 4 && !memcmp(start, "true", 4)) update->values[index] = 1;
        else if (size == 5 && !memcmp(start, "false", 5)) update->values[index] = 0;
        else return -1;
    } else if (index == AUTOLOAD_PROFILES_INDEX) {
        if (!update->profiles) {
            update->profiles = calloc(1, sizeof(*update->profiles));
            if (!update->profiles) return -1;
        }
        if (*start != '[' || json_visit_array(start, end, profile_array_item, update->profiles)) return -1;
    } else if (index == LAST_AUTOLOAD_PROFILE_INDEX) {
        if (json_decode_string(start, end, update->last_profile, sizeof(update->last_profile))) return -1;
        if (update->last_profile[0] && !valid_profile_id(update->last_profile)) return -1;
    } else {
        char *csv = index == AUTOLOAD_LIST_INDEX ? update->autoload : update->favorites;
        if (index == FAVORITES_INDEX && *start == '[') {
            if (json_visit_array(start, end, favorite_item, update)) return -1;
        } else if (json_decode_string(start, end, csv, LIST_CAPACITY)) return -1;
        char lines[LIST_CAPACITY];
        if (csv_lines(csv, lines, sizeof(lines))) return -1;
    }
    return 0;
}
int config_handle_set_json(const char *json) {
    Update update = {0};
    if (!json || json_visit_object(json, json + strlen(json), update_member, &update)) {
        free(update.profiles);
        return CONFIG_INVALID;
    }
    pthread_mutex_lock(&config_mutex);
    PldmgrConfig cfg;
    int result = read_config(&cfg);
    int *fields[] = {&cfg.autoload_enabled, &cfg.auto_browser_open, &cfg.autoload_delay,
        &cfg.scan_usb_payloads, &cfg.auto_install_app, &cfg.multi_sources_enabled, &cfg.kill_disc_player, &cfg.show_dashboard_icons, &cfg.autoload_return_to_dashboard, &cfg.autoload_return_home, &cfg.payload_api_enabled};
    for (size_t i = 0; i < SETTING_COUNT; i++) if (update.seen & (1u << i)) *fields[i] = update.values[i];
    /* Validate the entire request before any write. Individual files publish
     * atomically; on I/O failure prior successful file publications remain.
     * Lists go first, enabled/settings last: never enable an unsaved new list. */
    if (!result && (update.seen & (1u << AUTOLOAD_PROFILES_INDEX))) {
        if (update.seen & (1u << LAST_AUTOLOAD_PROFILE_INDEX)) {
            snprintf(update.profiles->last_profile, sizeof(update.profiles->last_profile), "%s", update.last_profile);
        } else {
            AutoloadProfiles *existing = calloc(1, sizeof(*existing));
            if (!existing) result = -1;
            else {
                if (load_autoload_profiles_unlocked(existing) == 0 && existing->last_profile[0]) {
                    snprintf(update.profiles->last_profile, sizeof(update.profiles->last_profile), "%s", existing->last_profile);
                }
                free(existing);
            }
        }
        if (!result) result = save_autoload_profiles_and_sync_unlocked(update.profiles);
    } else if (!result && (update.seen & (1u << LAST_AUTOLOAD_PROFILE_INDEX))) {
        if (access(AUTOLOAD_PROFILES_PATH, F_OK) == 0) {
            AutoloadProfiles *existing = calloc(1, sizeof(*existing));
            if (!existing) result = -1;
            else {
                result = load_autoload_profiles_unlocked(existing);
                if (!result) {
                    snprintf(existing->last_profile, sizeof(existing->last_profile), "%s", update.last_profile);
                    result = save_autoload_profiles_and_sync_unlocked(existing);
                }
                free(existing);
            }
        }
    } else if (!result && (update.seen & (1u << AUTOLOAD_LIST_INDEX))) {
        result = save_csv(AUTOLOAD_CONFIG_PATH, update.autoload);
        if (!result && access(AUTOLOAD_PROFILES_PATH, F_OK) == 0) {
            AutoloadProfiles *existing = calloc(1, sizeof(*existing));
            if (!existing) result = -1;
            else {
                result = load_autoload_profiles_unlocked(existing);
                if (!result) {
                    int active = resolve_active_profile_index(existing);
                    if (active < 0) {
                        snprintf(existing->items[0].id, sizeof(existing->items[0].id), "default");
                        snprintf(existing->items[0].name, sizeof(existing->items[0].name), "Default");
                        snprintf(existing->last_profile, sizeof(existing->last_profile), "default");
                        existing->count = 1;
                        active = 0;
                    }
                    result = csv_normalize(update.autoload, existing->items[active].list, sizeof(existing->items[active].list));
                    if (!result) result = write_autoload_profiles_file_unlocked(existing);
                }
                free(existing);
            }
        }
    }
    if (!result && (update.seen & (1u << FAVORITES_INDEX))) result = save_csv(FAVORITES_CONFIG_PATH, update.favorites);
    if (!result && (update.seen & ((1u << SETTING_COUNT) - 1))) result = write_config(&cfg);
    pthread_mutex_unlock(&config_mutex);
    free(update.profiles);
    if (!result && (update.seen & 1) && !update.values[0]) pldmgr_autoload_abort();
    return result;
}

int config_get_favorites_csv(char *out_buf, size_t max_size, int *out_file_exists) {
    if (!out_buf || !max_size) return -1;
    out_buf[0] = '\0';
    if (out_file_exists) *out_file_exists = 0;
    FILE *f = fopen(FAVORITES_CONFIG_PATH, "r");
    if (!f) return errno == ENOENT ? 0 : -1;
    if (out_file_exists) *out_file_exists = 1;
    char *line = malloc(max_size);
    if (!line) { fclose(f); return -1; }
    size_t length = 0, written = 0;
    int first = 1;
    for (;;) {
        int c = fgetc(f);
        if (c == 0 || (c == EOF && ferror(f))) goto failed;
        if (c == EOF || c == '\r' || c == '\n') {
            line[length] = '\0';
            char *start = line;
            while (*start && isspace((unsigned char)*start)) start++;
            char *end = line + length;
            while (end > start && isspace((unsigned char)end[-1])) end--;
            size_t count = (size_t)(end - start);
            if (count) {
                if (!first) {
                    if (written + 1 >= max_size) goto failed;
                    out_buf[written++] = ',';
                }
                if (count >= max_size - written) goto failed;
                memcpy(out_buf + written, start, count);
                written += count;
                out_buf[written] = '\0';
                first = 0;
            }
            length = 0;
            if (c == EOF) break;
        } else {
            if (length + 1 >= max_size) goto failed;
            line[length++] = (char)c;
        }
    }
    free(line);
    if (fclose(f) == 0) return 0;
    out_buf[0] = '\0';
    return -1;
failed:
    free(line);
    fclose(f);
    out_buf[0] = '\0';
    return -1;
}


int config_save_favorites_csv(const char *csv) {
    pthread_mutex_lock(&config_mutex);
    int result = save_csv(FAVORITES_CONFIG_PATH, csv);
    pthread_mutex_unlock(&config_mutex); return result;
}
int config_update_list_entry(const char *path, const char *old_key, const char *new_key) {
    if (!path || !old_key || !old_key[0] || strpbrk(old_key, ",\r\n") ||
        strlen(old_key) >= LIST_CAPACITY ||
        (new_key && (strlen(new_key) >= LIST_CAPACITY || strpbrk(new_key, ",\r\n")))) return -1;
    pthread_mutex_lock(&config_mutex);
    char *old = NULL; size_t size = 0; int result = -1;
    if (read_file_text(path, &old, &size)) { result = errno == ENOENT ? 0 : -1; goto done; }
    if (size > CONFIG_LIMIT || memchr(old, 0, size)) goto done;
    size_t capacity = size + 1;
    /* Each matching line may grow. Bound allocation even for legacy big files. */
    if (new_key) capacity += (size + 1) * (strlen(new_key) + 1);
    if (capacity > 16 * 1024 * 1024) goto done;
    char *text = malloc(capacity);
    if (!text) goto done;
    size_t pos = 0; int changed = 0; char *save = NULL;
    for (char *line = strtok_r(old, "\r\n", &save); line; line = strtok_r(NULL, "\r\n", &save)) {
        while (*line && isspace((unsigned char)*line)) line++;
        char *end = line + strlen(line);
        while (end > line && isspace((unsigned char)end[-1])) *--end = 0;
        if (!strcmp(line, old_key)) { changed = 1; line = (char *)new_key; }
        if (line && *line) { size_t n = strlen(line); memcpy(text + pos, line, n); pos += n; text[pos++] = '\n'; }
    }
    result = changed ? (pos >= LIST_CAPACITY ? -1 : write_file_text(path, text, pos)) : 0;
    free(text);
done:
    free(old); pthread_mutex_unlock(&config_mutex); return result;
}
int pldmgr_favorites_update_entry(const char *old_key, const char *new_key) {
    int result = config_update_list_entry(FAVORITES_CONFIG_PATH, old_key, new_key);
    if (result) pldmgr_log("[Favorites] Failed to update entry: %s\n", old_key ? old_key : "");
    return result;
}
