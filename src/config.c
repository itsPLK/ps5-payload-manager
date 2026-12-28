#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include "config.h"
#include "pldmgr.h"
#include "json_helpers.h"

/* Covers read/modify/write across settings, favorites and autoload edits.
 * Never call loader/autoload callbacks with this lock held. */
static pthread_mutex_t config_mutex = PTHREAD_MUTEX_INITIALIZER;
#define LIST_CAPACITY AUTOLOAD_LIST_CAPACITY
#define CONFIG_LIMIT (64 * 1024)
#define MAX_AUTOLOAD_PRESETS 8

static const char *setting_keys[] = {"AUTOLOAD_ENABLED", "AUTO_BROWSER_OPEN",
    "AUTOLOAD_DELAY", "SCAN_USB_PAYLOADS", "AUTO_INSTALL_APP", "MULTI_SOURCES_ENABLED", "KILL_DISC_PLAYER_ON_STARTUP", "SHOW_DASHBOARD_ICONS", "AUTOLOAD_RETURN_TO_DASHBOARD", "AUTOLOAD_RETURN_HOME", "PAYLOAD_API_ENABLED"};
enum { SETTING_COUNT = sizeof(setting_keys) / sizeof(setting_keys[0]),
    AUTOLOAD_LIST_INDEX = SETTING_COUNT, FAVORITES_INDEX, AUTOLOAD_PRESETS_INDEX };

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

typedef struct {
    char id[33], name[193], list[LIST_CAPACITY];
} AutoloadPreset;

typedef struct {
    char default_id[33];
    size_t count;
    AutoloadPreset entries[MAX_AUTOLOAD_PRESETS];
} AutoloadPresets;

static int preset_list_normalize(char *list) {
    char lines[LIST_CAPACITY];
    if (csv_lines(list, lines, sizeof(lines))) return -1;
    char *start = lines;
    for (char *end; (end = strchr(start, '\n')); start = end + 1) {
        if (end - start > AUTOLOAD_ENTRY_LIMIT) return -1;
        if (*start == '!') {
            if (start + 1 == end) return -1;
            long delay = 0;
            for (const char *p = start + 1; p < end; p++) {
                if (*p < '0' || *p > '9' || delay > AUTOLOAD_ENTRY_DELAY_LIMIT_MS / 10) return -1;
                delay = delay * 10 + (*p - '0');
                if (delay > AUTOLOAD_ENTRY_DELAY_LIMIT_MS) return -1;
            }
        }
        *end = end[1] ? ',' : '\0';
    }
    strcpy(list, lines);
    return 0;
}

static AutoloadPreset *find_preset(AutoloadPresets *presets, const char *id) {
    for (size_t i = 0; i < presets->count; i++)
        if (!strcmp(presets->entries[i].id, id)) return &presets->entries[i];
    return NULL;
}

static int preset_item(const char *start, const char *end, void *context) {
    AutoloadPresets *presets = context;
    if (presets->count == MAX_AUTOLOAD_PRESETS) return -1;
    AutoloadPreset *entry = &presets->entries[presets->count];
    const char *id_chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-";
    if (json_extract_string(start, end, "id", entry->id, sizeof(entry->id)) || !entry->id[0] ||
        entry->id[strspn(entry->id, id_chars)] || find_preset(presets, entry->id) ||
        json_extract_string(start, end, "name", entry->name, sizeof(entry->name)) ||
        json_extract_string(start, end, "list", entry->list, sizeof(entry->list)) ||
        preset_list_normalize(entry->list)) return -1;
    if (!entry->name[0] && strcmp(entry->id, "default")) return -1;
    for (const unsigned char *p = (const unsigned char *)entry->name; *p; p++)
        if (*p < 32 || *p == 127) return -1;
    presets->count++;
    return 0;
}

static int preset_member(const char *key, const char *start, const char *end, void *context) {
    AutoloadPresets *presets = context;
    if (!strcmp(key, "defaultId")) {
        if (presets->default_id[0] || json_decode_string(start, end, presets->default_id, sizeof(presets->default_id)) ||
            !presets->default_id[0]) return -1;
        return 0;
    }
    if (!strcmp(key, "presets")) {
        if (presets->count || json_visit_array(start, end, preset_item, presets) || !presets->count) return -1;
        return 0;
    }
    return -1;
}

static int parse_presets(const char *start, const char *end, AutoloadPresets *out) {
    memset(out, 0, sizeof(*out));
    if (end - start > AUTOLOAD_PRESETS_JSON_LIMIT || json_visit_object(start, end, preset_member, out) ||
        !find_preset(out, out->default_id)) return -1;
    return 0;
}

static int load_presets(AutoloadPresets *out) {
    int fd = open(AUTOLOAD_PRESETS_PATH, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return errno == ENOENT ? 0 : -1;
    struct stat status;
    if (fstat(fd, &status) || !S_ISREG(status.st_mode) || status.st_size > AUTOLOAD_PRESETS_JSON_LIMIT) {
        close(fd);
        return -1;
    }
    FILE *file = fdopen(fd, "rb");
    if (!file) { close(fd); return -1; }
    char *text = malloc(AUTOLOAD_PRESETS_JSON_LIMIT + 1);
    if (!text) { fclose(file); return -1; }
    size_t size = fread(text, 1, AUTOLOAD_PRESETS_JSON_LIMIT + 1, file);
    int failed = ferror(file);
    if (fclose(file)) failed = 1;
    if (!failed) failed = parse_presets(text, text + size, out);
    free(text);
    return failed ? -1 : 1;
}

static char *serialize_presets(const AutoloadPresets *presets) {
    char *json = malloc(AUTOLOAD_PRESETS_JSON_LIMIT + 1);
    if (!json) return NULL;
    JsonListBuilder jb = {json, AUTOLOAD_PRESETS_JSON_LIMIT + 1, 0, 1, 0};
    json_append(&jb, "{\"defaultId\":\"%s\",\"presets\":[", presets->default_id);
    for (size_t i = 0; i < presets->count; i++) {
        const AutoloadPreset *entry = &presets->entries[i];
        char name[6 * sizeof(entry->name)], list[6 * LIST_CAPACITY];
        json_escape_checked(&jb, entry->name, name, sizeof(name));
        json_escape_checked(&jb, entry->list, list, sizeof(list));
        json_append(&jb, "%s{\"id\":\"%s\",\"name\":\"%s\",\"list\":\"%s\"}", i ? "," : "", entry->id, name, list);
    }
    json_append(&jb, "]}");
    if (jb.error) { free(json); return NULL; }
    return json;
}

static int save_presets(const AutoloadPresets *presets) {
    char *json = serialize_presets(presets);
    if (!json) return -1;
    int result = ensure_dir_recursive(BASE_DATA_DIR) ? -1 : write_file_text(AUTOLOAD_PRESETS_PATH, json, strlen(json));
    free(json);
    return result;
}

int config_get_autoload_presets(char **json, char *default_list, size_t capacity) {
    if (json) *json = NULL;
    AutoloadPresets *presets = malloc(sizeof(*presets));
    if (!presets) return -1;
    int result = load_presets(presets);
    if (result > 0) {
        const AutoloadPreset *entry = find_preset(presets, presets->default_id);
        if (default_list && strlen(entry->list) >= capacity) result = -1;
        if (result > 0 && json && !(*json = serialize_presets(presets))) result = -1;
        if (result > 0 && default_list) strcpy(default_list, entry->list);
    }
    free(presets);
    return result;
}

/* A legacy list update still edits the configured startup sequence. */
static int save_default_autoload(char *csv) {
    AutoloadPresets *presets = malloc(sizeof(*presets));
    if (!presets) return -1;
    int result = load_presets(presets);
    if (!result) result = save_csv(AUTOLOAD_CONFIG_PATH, csv);
    else if (result > 0) {
        if (preset_list_normalize(csv)) result = CONFIG_INVALID;
        else {
            strcpy(find_preset(presets, presets->default_id)->list, csv);
            result = save_presets(presets);
        }
    }
    free(presets);
    return result;
}

typedef struct {
    unsigned seen;
    int values[SETTING_COUNT], allocation_failed;
    char autoload[LIST_CAPACITY], favorites[LIST_CAPACITY];
    AutoloadPresets *presets;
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
    if (!strcmp(key, "AUTOLOAD_LIST")) index = AUTOLOAD_LIST_INDEX;
    else if (!strcmp(key, "FAVORITES")) index = FAVORITES_INDEX;
    else if (!strcmp(key, "AUTOLOAD_PRESETS")) index = AUTOLOAD_PRESETS_INDEX;
    if (index == AUTOLOAD_LIST_INDEX && strcmp(key, "AUTOLOAD_LIST")) return 0; /* read-only/unknown fields */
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
    } else if (index == AUTOLOAD_PRESETS_INDEX) {
        update->presets = malloc(sizeof(*update->presets));
        if (!update->presets) { update->allocation_failed = 1; return -1; }
        if (parse_presets(start, end, update->presets)) return -1;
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
    if (!json || json_visit_object(json, json + strlen(json), update_member, &update) ||
        (update.presets && (update.seen & (1u << AUTOLOAD_LIST_INDEX)))) {
        free(update.presets);
        return update.allocation_failed ? -1 : CONFIG_INVALID;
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
    if (!result && (update.seen & (1u << AUTOLOAD_LIST_INDEX))) result = save_default_autoload(update.autoload);
    if (!result && update.presets) result = save_presets(update.presets);
    if (!result && (update.seen & (1u << FAVORITES_INDEX))) result = save_csv(FAVORITES_CONFIG_PATH, update.favorites);
    if (!result && (update.seen & ((1u << SETTING_COUNT) - 1))) result = write_config(&cfg);
    pthread_mutex_unlock(&config_mutex);
    free(update.presets);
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

/* A removed or replaced slot must be updated in every preset. */
static int remap_autoload_presets(const char *old_key, const char *new_key) {
    AutoloadPresets *presets = malloc(sizeof(*presets));
    if (!presets) return -1;
    int result = load_presets(presets), changed = 0;
    if (result <= 0) goto done;
    for (size_t i = 0; i < presets->count; i++) {
        char output[LIST_CAPACITY] = "", *save = NULL;
        size_t used = 0;
        char *list = presets->entries[i].list;
        for (char *entry = strtok_r(list, ",", &save); entry; entry = strtok_r(NULL, ",", &save)) {
            const char *value = entry;
            if (!strcmp(entry, old_key)) { changed = 1; value = new_key; }
            if (!value || !*value) continue;
            size_t length = strlen(value);
            if (used + (used != 0) + length >= sizeof(output)) { result = -1; goto done; }
            if (used) output[used++] = ',';
            memcpy(output + used, value, length + 1);
            used += length;
        }
        strcpy(list, output);
        if (preset_list_normalize(list)) { result = -1; goto done; }
    }
    if (changed && save_presets(presets)) result = -1;
done:
    free(presets);
    return result;
}

int config_update_list_entry(const char *path, const char *old_key, const char *new_key) {
    if (!path || !old_key || !old_key[0] || strpbrk(old_key, ",\r\n") ||
        strlen(old_key) >= LIST_CAPACITY ||
        (new_key && (strlen(new_key) >= LIST_CAPACITY || strpbrk(new_key, ",\r\n")))) return -1;
    pthread_mutex_lock(&config_mutex);
    char *old = NULL; size_t size = 0; int result = -1;
    if (!strcmp(path, AUTOLOAD_CONFIG_PATH)) {
        result = remap_autoload_presets(old_key, new_key);
        if (result) { result = result > 0 ? 0 : -1; goto done; }
        result = -1;
    }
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
