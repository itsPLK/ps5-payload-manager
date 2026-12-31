#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <curl/curl.h>
#include <ctype.h>

#include "sources.h"
#include "versions.h"
#include "repository.h"
#include "slot.h"
#include "sha256.h"
#include "json_helpers.h"
#include "config.h"
#include "pldmgr.h"
#include "payload_mgr.h"
#include "autoload.h"

/* ── Source entry type ─────────────────────────────────────── */

typedef struct {
    char id[64];
    char name[256];
    char url[1024];
    int  removable;
} SourceEntry;

/* ── Load / Save sources from SOURCES_CONFIG_PATH ──────────── */

static pthread_mutex_t sources_mutex = PTHREAD_MUTEX_INITIALIZER;
typedef struct { SourceEntry *entries; int count; int found; } SourceParse;
static void default_source(SourceEntry *out) {
    memset(out, 0, sizeof(SourceEntry) * MAX_SOURCES);
    snprintf(out[0].id, sizeof(out[0].id), "default");
    snprintf(out[0].name, sizeof(out[0].name), "Official Repository");
    snprintf(out[0].url, sizeof(out[0].url), "%s", REPOSITORY_SOURCE_URL);
}
static int source_item(const char *start, const char *end, void *context) {
    SourceParse *parse = context;
    SourceEntry entry = {.removable = 1};
    if (json_extract_string(start, end, "id", entry.id, sizeof(entry.id)) ||
        json_extract_string(start, end, "name", entry.name, sizeof(entry.name)) ||
        json_extract_string(start, end, "url", entry.url, sizeof(entry.url)) ||
        !entry.id[0] || !entry.name[0] || !entry.url[0]) return -1;
    if (!strcmp(entry.id, "default")) return 0;
    if (is_legacy_official_repo_url(entry.url)) {
        snprintf(entry.url, sizeof(entry.url), "%s", REPOSITORY_SOURCE_URL);
    }
    if (parse->count >= MAX_SOURCES) return -1;
    for (int i = 0; i < parse->count; i++)
        if (!strcmp(parse->entries[i].id, entry.id)) return -1;
    parse->entries[parse->count++] = entry;
    return 0;
}
static int source_member(const char *key, const char *start, const char *end, void *context) {
    SourceParse *parse = context;
    if (strcmp(key, "sources")) return 0;
    if (parse->found++) return -1;
    return json_visit_array(start, end, source_item, context);
}
static int parse_sources(const char *json, size_t size, SourceEntry *out, int *out_count) {
    default_source(out);
    SourceParse parse = {.entries=out, .count=1};
    if (json_visit_object(json, json + size, source_member, &parse) || !parse.found) return -1;
    *out_count = parse.count; return 0;
}
static int load_sources(SourceEntry *out, int *out_count) {
    default_source(out); *out_count = 1;
    char *json = NULL; size_t size = 0;
    if (read_file_text(SOURCES_CONFIG_PATH, &json, &size)) return errno == ENOENT ? 0 : -1;
    int result = parse_sources(json, size, out, out_count);
    free(json); return result;
}

static int save_sources(SourceEntry *sources, int count) {
    size_t size = MAX_SOURCES * (6 * sizeof(SourceEntry) + 128) + 64;
    char *buf = malloc(size);
    if (!buf) return -1;
    JsonListBuilder jb = { buf, size, 0, 1, 0 };

    ensure_dir_recursive(BASE_DATA_DIR);

    json_append(&jb, "{\"sources\":[\n");
    for (int i = 0; i < count; i++) {
        char id_e[6 * 128], name_e[6 * 256], url_e[6 * 1024];
        json_escape_checked(&jb, sources[i].id, id_e, sizeof(id_e));
        json_escape_checked(&jb, sources[i].name, name_e, sizeof(name_e));
        json_escape_checked(&jb, sources[i].url, url_e, sizeof(url_e));
        if (json_append(&jb, "  {\"id\":\"%s\",\"name\":\"%s\",\"url\":\"%s\",\"removable\":%s}%s\n",
            id_e, name_e, url_e,
            sources[i].removable ? "true" : "false",
            (i < count - 1) ? "," : "") != 0) {
            break;
        }
    }
    json_append(&jb, "]}\n");

    int result = jb.error ? -1 : write_file_text(SOURCES_CONFIG_PATH, buf, jb.pos);
    free(buf);
    return result;
}

/* ── Public API ────────────────────────────────────────────── */

int sources_list_json(char *buf, size_t size) {
    if (!buf || !size) return -1;
    buf[0] = '\0';
    SourceEntry *sources = calloc(MAX_SOURCES, sizeof(SourceEntry));
    if (!sources) return -1;
    int count = 0;
    if (load_sources(sources, &count)) { free(sources); return -1; }

    JsonListBuilder jb = { buf, size, 0, 1, 0 };
    buf[0] = '\0';

    json_append(&jb, "{\"sources\":[\n");
    for (int i = 0; i < count; i++) {
        char id_e[6 * 128], name_e[6 * 256], url_e[6 * 1024];
        json_escape_checked(&jb, sources[i].id, id_e, sizeof(id_e));
        json_escape_checked(&jb, sources[i].name, name_e, sizeof(name_e));
        json_escape_checked(&jb, sources[i].url, url_e, sizeof(url_e));
        if (json_append(&jb, "  {\"id\":\"%s\",\"name\":\"%s\",\"url\":\"%s\",\"removable\":%s}%s\n",
            id_e, name_e, url_e,
            sources[i].removable ? "true" : "false",
            (i < count - 1) ? "," : "") != 0) {
            break;
        }
    }
    json_append(&jb, "]}\n");
    free(sources);
    return jb.error ? -1 : 0;
}

int sources_save(const char *json, size_t len) {
    if (!json || !len) return CONFIG_INVALID;
    SourceEntry *sources = calloc(MAX_SOURCES, sizeof(SourceEntry));
    if (!sources) return -1;
    int count = 0;
    if (parse_sources(json, len, sources, &count)) { free(sources); return CONFIG_INVALID; }
    pthread_mutex_lock(&sources_mutex);
    int result = save_sources(sources, count);
    pthread_mutex_unlock(&sources_mutex);
    free(sources); return result;
}

static int merge_source(const char *url, const char *source_name, char *msg_buf, size_t msg_size) {
    SourceEntry *sources = calloc(MAX_SOURCES, sizeof(SourceEntry));
    if (!sources) {
        snprintf(msg_buf, msg_size, "Memory allocation failed");
        return -1;
    }
    int src_count = 0;
    if (load_sources(sources, &src_count)) { free(sources); snprintf(msg_buf, msg_size, "Failed to read sources"); return -1; }

    if (src_count >= MAX_SOURCES) {
        free(sources);
        snprintf(msg_buf, msg_size, "Maximum number of sources (%d) reached", MAX_SOURCES);
        return -1;
    }

    for (int i = 0; i < src_count; i++) {
        if (strcmp(sources[i].url, url) == 0) {
            free(sources);
            snprintf(msg_buf, msg_size, "Source already added");
            return -1;
        }
    }

    char new_id[64];
    char hash[16]; slot_source_hash(url, hash, sizeof(hash));
    snprintf(new_id, sizeof(new_id), "source_%s", hash);
    for (int suffix = 1;; suffix++) {
        int found = 0;
        for (int i = 0; i < src_count; i++) if (!strcmp(sources[i].id, new_id)) found = 1;
        if (!found) break;
        snprintf(new_id, sizeof(new_id), "source_%s_%d", hash, suffix);
    }

    strncpy(sources[src_count].id,   new_id,      sizeof(sources[src_count].id) - 1);
    strncpy(sources[src_count].name, source_name, sizeof(sources[src_count].name) - 1);
    strncpy(sources[src_count].url,  url,         sizeof(sources[src_count].url) - 1);
    sources[src_count].removable = 1;
    src_count++;

    if (save_sources(sources, src_count) != 0) {
        free(sources);
        snprintf(msg_buf, msg_size, "Failed to save sources");
        return -1;
    }

    free(sources);
    snprintf(msg_buf, msg_size, "%s", source_name);
    return 0;
}

int sources_add(const char *url, char *msg_buf, size_t msg_size) {
    char tmp_path[512];
    char *json = NULL;
    size_t json_size = 0;
    RepoPayload *items = NULL;
    size_t count = 0;
    char source_name[256] = "";

    if (!url || !url[0]) {
        snprintf(msg_buf, msg_size, "URL is empty");
        return -1;
    }

    ensure_dir_recursive(BASE_DATA_DIR);
    snprintf(tmp_path, sizeof(tmp_path), "%s/.source-XXXXXX", BASE_DATA_DIR);
    int fd = mkstemp(tmp_path);
    if (fd < 0) { snprintf(msg_buf, msg_size, "Failed to create validation file"); return -1; }
    if (close(fd)) { remove(tmp_path); snprintf(msg_buf, msg_size, "Failed to close validation file"); return -1; }
    if (strlen(url) >= sizeof(((SourceEntry *)0)->url)) {
        remove(tmp_path); snprintf(msg_buf, msg_size, "URL is too long"); return -1;
    }

    if (download_to_file_limited(url, tmp_path, PLDMGR_MANIFEST_DOWNLOAD_LIMIT) != 0) {
        snprintf(msg_buf, msg_size, "URL unreachable or download failed");
        remove(tmp_path);
        return -1;
    }

    if (read_file_text(tmp_path, &json, &json_size) != 0 || !json || json_size == 0) {
        snprintf(msg_buf, msg_size, "Failed to read downloaded JSON");
        remove(tmp_path);
        if (json) free(json);
        return -1;
    }
    remove(tmp_path);

    /* Decode the actual top-level name, including escaped Unicode/quotes. */
    json_extract_string_prefix(json, json + json_size, "name", source_name, sizeof(source_name));
    if (!source_name[0]) {
        const char *host = strstr(url, "://");
        host = host ? host + 3 : url;
        size_t pos = 0;
        while (*host && *host != '/' && *host != ':' && pos < sizeof(source_name) - 1)
            source_name[pos++] = *host++;
        source_name[pos] = '\0';
    }

    if (parse_repository_payloads(json, &items, &count) != 0 || count == 0) {
        free(json);
        if (items) free(items);
        snprintf(msg_buf, msg_size, "No valid payloads found in source JSON");
        return -1;
    }
    free(items);
    free(json);

    pthread_mutex_lock(&sources_mutex);
    int result = merge_source(url, source_name, msg_buf, msg_size);
    pthread_mutex_unlock(&sources_mutex);
    return result;
}

static int remove_source(int index, char *msg_buf, size_t msg_size) {
    if (index <= 0) {
        snprintf(msg_buf, msg_size, "Cannot remove the default source");
        return -1;
    }

    SourceEntry *sources = calloc(MAX_SOURCES, sizeof(SourceEntry));
    if (!sources) {
        snprintf(msg_buf, msg_size, "Memory allocation failed");
        return -1;
    }
    int count = 0;
    if (load_sources(sources, &count)) { free(sources); snprintf(msg_buf, msg_size, "Failed to read sources"); return -1; }

    if (index >= count) {
        free(sources);
        snprintf(msg_buf, msg_size, "Invalid source index");
        return -1;
    }

    for (int i = index; i < count - 1; i++) {
        sources[i] = sources[i + 1];
    }
    count--;

    if (save_sources(sources, count) != 0) {
        free(sources);
        snprintf(msg_buf, msg_size, "Failed to save sources");
        return -1;
    }

    free(sources);
    snprintf(msg_buf, msg_size, "OK");
    return 0;
}

int sources_remove(int index, char *msg_buf, size_t msg_size) {
    pthread_mutex_lock(&sources_mutex);
    int result = remove_source(index, msg_buf, msg_size);
    pthread_mutex_unlock(&sources_mutex);
    return result;
}

/* ── Hash-based cache paths ────────────────────────────────── */

static void get_cache_paths(const char *url, char *cache_path, size_t csize,
                            char *ts_path, size_t tsize) {
    char h8[16];
    slot_source_hash(url, h8, sizeof(h8));
    snprintf(cache_path, csize, "%s/repo_cache_%s.json", BASE_DATA_DIR, h8);
    snprintf(ts_path, tsize, "%s/repo_cache_%s.json.ts", BASE_DATA_DIR, h8);
}

static pthread_mutex_t repository_cache_mutex = PTHREAD_MUTEX_INITIALIZER;

static int ensure_catalog_fresh(const char *url, int force_refresh) {
    if (!url || !url[0]) return -1;

    char cache_path[512], ts_path[512];
    get_cache_paths(url, cache_path, sizeof(cache_path), ts_path, sizeof(ts_path));

    long last_update = 0;
    time_t now = time(NULL);

    ensure_dir_recursive(BASE_DATA_DIR);

    FILE *tf = fopen(ts_path, "r");
    if (tf) {
        fscanf(tf, "%ld", &last_update);
        fclose(tf);
    }

    if (!force_refresh && access(cache_path, F_OK) == 0) {
        long delta = (long)now - last_update;
        if (delta >= 0 && delta < REPOSITORY_REFRESH_INTERVAL_SEC) {
            return 0;
        }
    }

    char tmp_path[512];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp-XXXXXX", cache_path);
    int fd = mkstemp(tmp_path);
    if (fd < 0) return -1;
    if (close(fd)) { remove(tmp_path); return -1; }
    if (download_to_file_limited(url, tmp_path, PLDMGR_MANIFEST_DOWNLOAD_LIMIT) != 0) {
        remove(tmp_path); return -1;
    }

    char *json = NULL;
    size_t json_size = 0;
    if (read_file_text(tmp_path, &json, &json_size) != 0 || !json || json_size == 0) {
        if (json) free(json);
        remove(tmp_path);
        return -1;
    }

    RepoPayload *items = NULL;
    size_t count = 0;
    if (parse_repository_payloads(json, &items, &count) != 0 || count == 0) {
        free(items);
        free(json);
        remove(tmp_path);
        return -1;
    }
    free(items);
    free(json);

    if (rename(tmp_path, cache_path) != 0) {
        remove(tmp_path);
        return -1;
    }

    char timestamp[64];
    int timestamp_size = snprintf(timestamp, sizeof(timestamp), "%ld", (long)now);
    if (timestamp_size < 0 || (size_t)timestamp_size >= sizeof(timestamp) ||
        write_file_text(ts_path, timestamp, (size_t)timestamp_size)) return -1;
    if (!strcmp(url, REPOSITORY_SOURCE_URL) && config_write_last_update((long)now)) return -1;

    return 0;
}

#define ICON_CATALOG_LIMIT ((size_t)4 * 1024 * 1024 - 1024)
#define ICON_REFRESH_SECONDS (7L * 86400)
#define ICON_RETRY_SECONDS 3600L

typedef struct {
    char (*keys)[128];
    size_t count;
    const char *map_start, *map_end;
    int found;
} IconCatalog;

static int valid_icon(const char *value) {
    const char *prefixes[] = {"data:image/png;base64,", "data:image/jpeg;base64,", "data:image/svg+xml;base64,"};
    const char *data = NULL;
    for (size_t i = 0; i < sizeof(prefixes)/sizeof(prefixes[0]); i++)
        if (!strncmp(value, prefixes[i], strlen(prefixes[i]))) data = value + strlen(prefixes[i]);
    if (!data || !*data || strlen(value) > 12288 || strlen(data) % 4) return 0;
    size_t n = strlen(data), padding = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)data[i];
        if (c == '=') { if (i < n - 2 || ++padding > 2) return 0; }
        else if (padding || !((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '+' || c == '/')) return 0;
    }
    return 1;
}
static int icon_member(const char *key, const char *start, const char *end, void *context) {
    IconCatalog *catalog = context; char value[12289];
    if (!key[0] || strlen(key) >= 128 || catalog->count >= 4096 ||
        json_decode_string(start, end, value, sizeof(value)) || !valid_icon(value)) return -1;
    for (size_t i = 0; i < catalog->count; i++) if (!strcmp(catalog->keys[i], key)) return -1;
    strcpy(catalog->keys[catalog->count++], key);
    return 0;
}
static int icon_wrapper(const char *key, const char *start, const char *end, void *context) {
    IconCatalog *catalog = context;
    if (strcmp(key, "icons")) return 0;
    if (catalog->found++) return -1;
    catalog->map_start = start; catalog->map_end = end;
    return json_visit_object(start, end, icon_member, catalog);
}
static int parse_icons(const char *json, size_t size, IconCatalog *catalog) {
    memset(catalog, 0, sizeof(*catalog));
    if (size > ICON_CATALOG_LIMIT) return -1;
    catalog->keys = calloc(4096, sizeof(*catalog->keys));
    if (!catalog->keys) return -1;
    int result = json_visit_object(json, json + size, icon_wrapper, catalog) || !catalog->found;
    if (result) { free(catalog->keys); catalog->keys = NULL; }
    return result ? -1 : 0;
}
static void digest_text(const char *text, char hex[65]) {
    SHA256_CTX ctx; unsigned char hash[32];
    sha256_init(&ctx); sha256_update(&ctx, (const unsigned char *)text, strlen(text)); sha256_final(&ctx, hash);
    for (size_t i = 0; i < 32; i++) snprintf(hex + 2*i, 3, "%02x", hash[i]);
}
static void icon_paths(const char *url, char path[512], char meta[512]) {
    char hex[65]; digest_text(url, hex);
    snprintf(path, 512, "%s/repo_icons_%s.json", BASE_DATA_DIR, hex);
    snprintf(meta, 512, "%s/repo_icons_%s.meta", BASE_DATA_DIR, hex);
}
static int read_icons(const char *path, char **text, size_t *size, IconCatalog *catalog) {
    struct stat st;
    *text = NULL;
    if (stat(path, &st) || !S_ISREG(st.st_mode) || st.st_size < 0 || (size_t)st.st_size > ICON_CATALOG_LIMIT ||
        read_file_text(path, text, size)) return -1;
    if (parse_icons(*text, *size, catalog)) { free(*text); *text = NULL; return -1; }
    return 0;
}
static int resolve_icons_url(const char *base, const char *catalog, char out[1024]) {
    char relative[1024]; out[0] = 0;
    if (!catalog || json_extract_string(catalog, catalog + strlen(catalog), "icons_url", relative, sizeof(relative)) || !relative[0]) return -1;
    CURLU *url = curl_url(); char *resolved = NULL, *scheme = NULL, *user = NULL;
    if (!url) return -1;
    int ok = !curl_url_set(url, CURLUPART_URL, base, 0) && !curl_url_set(url, CURLUPART_URL, relative, 0) &&
        !curl_url_get(url, CURLUPART_SCHEME, &scheme, 0) && (!strcmp(scheme, "http") || !strcmp(scheme, "https")) &&
        (strncasecmp(base, "https://", 8) || !strcmp(scheme, "https")) &&
        curl_url_get(url, CURLUPART_USER, &user, 0) == CURLUE_NO_USER &&
        !curl_url_set(url, CURLUPART_FRAGMENT, NULL, 0) && !curl_url_get(url, CURLUPART_URL, &resolved, 0) && strlen(resolved) < 1024;
    if (ok) strcpy(out, resolved);
    curl_free(user); curl_free(scheme); curl_free(resolved); curl_url_cleanup(url);
    return ok ? 0 : -1;
}
static long meta_time(const char *json, const char *key) {
    char value[32], *end;
    if (json_extract_string(json, json + strlen(json), key, value, sizeof(value))) return 0;
    errno = 0; long number = strtol(value, &end, 10);
    return errno || end == value || *end || number < 0 ? 0 : number;
}
static int missing_compare(const void *a, const void *b) { return strcmp(a, b); }
static int missing_icons(IconCatalog *icons, RepoPayload *items, size_t count, char digest[65]) {
    char (*missing)[128] = calloc(count ? count : 1, 128);
    if (!missing) return -1;
    size_t n = 0;
    for (size_t i = 0; i < count; i++) {
        if (!items[i].icon_key[0]) continue;
        size_t k = 0;
        while (k < icons->count && strcmp(items[i].icon_key, icons->keys[k])) k++;
        if (k == icons->count) strcpy(missing[n++], items[i].icon_key);
    }
    qsort(missing, n, 128, missing_compare);
    SHA256_CTX ctx; unsigned char hash[32]; sha256_init(&ctx);
    for (size_t i = 0; i < n; i++)
        if (!i || strcmp(missing[i], missing[i-1])) sha256_update(&ctx, (unsigned char *)missing[i], strlen(missing[i]) + 1);
    sha256_final(&ctx, hash);
    for (size_t i = 0; i < 32; i++) snprintf(digest + 2*i, 3, "%02x", hash[i]);
    free(missing); return n ? 1 : 0;
}
static void ensure_icons(const char *source, const char *catalog, RepoPayload *items, size_t count, char revision[65]) {
    char url[1024], path[512], meta[512]; revision[0] = 0;
    if (resolve_icons_url(source, catalog, url)) return;
    icon_paths(source, path, meta);
    char *old = NULL, *state = NULL; size_t size = 0, state_size = 0;
    IconCatalog icons = {0};
    int cached = !read_icons(path, &old, &size, &icons);
    read_file_text(meta, &state, &state_size);
    const char *metadata = state ? state : "{}";
    char old_url[1024] = "", attempt_url[1024] = "", old_missing[65] = "", missing[65] = "";
    json_extract_string(metadata, metadata + strlen(metadata), "url", old_url, sizeof(old_url));
    json_extract_string(metadata, metadata + strlen(metadata), "attempt_url", attempt_url, sizeof(attempt_url));
    json_extract_string(metadata, metadata + strlen(metadata), "missing", old_missing, sizeof(old_missing));
    long updated = meta_time(metadata, "updated"), attempted = meta_time(metadata, "attempted"), now = (long)time(NULL);
    int unknown = missing_icons(&icons, items, count, missing);
    int changed = strcmp(old_url, url) != 0;
    int due = !cached || changed || now < updated || now - updated >= ICON_REFRESH_SECONDS || unknown > 0;
    int retry = strcmp(attempt_url, url) || strcmp(old_missing, missing) || now < attempted || now - attempted >= ICON_RETRY_SECONDS;
    if (unknown >= 0 && due && retry) {
        char temporary[544]; snprintf(temporary, sizeof(temporary), "%s.tmp-XXXXXX", path);
        int fd = mkstemp(temporary);
        if (fd >= 0) {
            int ready = !close(fd);
            char *fresh = NULL; size_t fresh_size = 0; IconCatalog downloaded = {0};
            if (ready && !download_to_file_limited(url, temporary, ICON_CATALOG_LIMIT) &&
                !read_icons(temporary, &fresh, &fresh_size, &downloaded) && !rename(temporary, path)) {
                updated = now; strcpy(old_url, url);
            }
            free(downloaded.keys); free(fresh); remove(temporary);
        }
        char escaped[6 * 1024], cached_url[6 * 1024], output[16384]; JsonListBuilder builder = {output, sizeof(output), 0, 1, 0};
        json_escape_checked(&builder, url, escaped, sizeof(escaped));
        json_escape_checked(&builder, old_url, cached_url, sizeof(cached_url));
        json_append(&builder, "{\"url\":\"%s\",\"attempt_url\":\"%s\",\"updated\":\"%ld\",\"attempted\":\"%ld\",\"missing\":\"%s\"}", cached_url, escaped, updated, now, missing);
        if (!builder.error) write_file_text(meta, output, builder.pos);
    }
    free(icons.keys); free(old); free(state);
    IconCatalog current = {0}; char *text = NULL; size_t current_size;
    if (!read_icons(path, &text, &current_size, &current)) compute_sha256_file(path, revision);
    free(current.keys); free(text);
}

int sources_ensure_fresh(const char *url, int force_refresh) {
    pthread_mutex_lock(&repository_cache_mutex);
    int result = ensure_catalog_fresh(url, force_refresh);
    pthread_mutex_unlock(&repository_cache_mutex);
    return result;
}

size_t sources_icons_json(const char *source_id, char *buf, size_t size) {
    if (!source_id || !buf || !size) return 0;
    buf[0] = 0; size_t result = 0;
    pthread_mutex_lock(&repository_cache_mutex);
    SourceEntry *sources = calloc(MAX_SOURCES, sizeof(*sources)); int count = 0;
    if (sources && !load_sources(sources, &count)) for (int i = 0; i < count; i++) {
        if (strcmp(sources[i].id, source_id)) continue;
        char path[512], meta[512], *text = NULL; size_t length = 0; IconCatalog icons = {0};
        icon_paths(sources[i].url, path, meta);
        if (!read_icons(path, &text, &length, &icons) && length < size) { memcpy(buf, text, length); buf[length] = 0; result = length; }
        free(icons.keys); free(text); break;
    }
    free(sources);
    pthread_mutex_unlock(&repository_cache_mutex);
    return result;
}

/* Keep only the last upstream list, so choosing a row does not consume a
 * second GitHub request. The catalog is still resolved on every install. */
static pthread_mutex_t versions_mutex = PTHREAD_MUTEX_INITIALIZER;

static struct {
    char asset[1024];
    RepoVersion *rows;
    size_t count;
    time_t checked;
} release_cache;

static void clear_release_cache(void) {
    pthread_mutex_lock(&versions_mutex);
    free(release_cache.rows);
    memset(&release_cache, 0, sizeof(release_cache));
    pthread_mutex_unlock(&versions_mutex);
}

static int cache_filename(const char *name) {
    size_t prefix, digits;
    if (!strncmp(name, "repo_cache_", 11)) { prefix = 11; digits = 8; }
    else if (!strncmp(name, "repo_icons_", 11)) { prefix = 11; digits = 64; }
    else return 0;
    if (strlen(name) < prefix + digits) return 0;
    for (size_t i = prefix; i < prefix + digits; i++) if (!isxdigit((unsigned char)name[i])) return 0;
    const char *suffix = name + prefix + digits;
    if (!strcmp(suffix, ".json") || (digits == 8 && !strcmp(suffix, ".json.ts")) || (digits == 64 && !strcmp(suffix, ".meta"))) return 1;
    const char *temporary = NULL;
    if (!strncmp(suffix, ".json.tmp-", 10)) temporary = suffix + 10;
    if (digits == 8 && !strncmp(suffix, ".json.ts.tmp-", 13)) temporary = suffix + 13;
    if (digits == 64 && !strncmp(suffix, ".meta.tmp-", 10)) temporary = suffix + 10;
    if (!temporary || strlen(temporary) != 6) return 0;
    for (size_t i = 0; i < 6; i++) if (!isalnum((unsigned char)temporary[i])) return 0;
    return 1;
}
int sources_clear_cache(void) {
    clear_release_cache();

    pthread_mutex_lock(&repository_cache_mutex);

    DIR *directory = opendir(BASE_DATA_DIR);
    int result = directory ? 0 : (errno == ENOENT ? 0 : -1);

    if (directory) {
        struct dirent *entry;

        while ((entry = readdir(directory))) {
            if (cache_filename(entry->d_name)) {
                if (unlinkat(dirfd(directory), entry->d_name, 0) && errno != ENOENT) {
                    result = -1;
                }
            }
        }

        closedir(directory);
    }

    pthread_mutex_unlock(&repository_cache_mutex);

    return result;
}

static void update_source_catalog_name(SourceEntry *source, const char *json, size_t json_size) {
    if (!source || !source->removable || !strcmp(source->id, "default") || !json || !json_size) return;
    char fresh_name[sizeof(source->name)] = "";
    int rc = json_extract_string_prefix(json, json + json_size, "name", fresh_name, sizeof(fresh_name));
    if (rc < 0 || fresh_name[0] == '\0' || strcmp(fresh_name, source->name) == 0) {
        return;
    }

    pthread_mutex_lock(&sources_mutex);
    SourceEntry *latest_sources = calloc(MAX_SOURCES, sizeof(SourceEntry));
    int latest_count = 0;
    int matched = 0;
    if (latest_sources && load_sources(latest_sources, &latest_count) == 0) {
        int updated = 0;
        for (int i = 0; i < latest_count; i++) {
            if (strcmp(latest_sources[i].id, source->id) == 0 ||
                strcmp(latest_sources[i].url, source->url) == 0) {
                matched = 1;
                if (strcmp(latest_sources[i].name, fresh_name) != 0) {
                    strncpy(latest_sources[i].name, fresh_name, sizeof(latest_sources[i].name) - 1);
                    latest_sources[i].name[sizeof(latest_sources[i].name) - 1] = '\0';
                    updated = 1;
                }
                break;
            }
        }
        if (updated) {
            save_sources(latest_sources, latest_count);
        }
    }
    free(latest_sources);
    pthread_mutex_unlock(&sources_mutex);

    if (matched) {
        strncpy(source->name, fresh_name, sizeof(source->name) - 1);
        source->name[sizeof(source->name) - 1] = '\0';
    }
}

static size_t repository_list_locked(char *buf, size_t size, int force_refresh) {
    if (!buf || !size) return 0;
    SourceEntry *sources = calloc(MAX_SOURCES, sizeof(SourceEntry));
    if (!sources) {
        if (buf && size > 0) buf[0] = '\0';
        return 0;
    }
    int src_count = 0;
    if (load_sources(sources, &src_count)) { free(sources); buf[0] = 0; return 0; }

    /* Single-source mode: if multi_sources is off, only use source 0 */
    PldmgrConfig cfg;
    config_read(&cfg);
    if (!cfg.multi_sources_enabled && src_count > 1) {
        src_count = 1;
    }

    JsonListBuilder jb = { buf, size, 0, 1, 0 };
    buf[0] = '\0';

    json_append(&jb, "{\"sources\":[\n");

    for (int si = 0; si < src_count; si++) {
        int fetch_ok = (ensure_catalog_fresh(sources[si].url, force_refresh) == 0);

        char cache_path[512], ts_path[512];
        get_cache_paths(sources[si].url, cache_path, sizeof(cache_path), ts_path, sizeof(ts_path));

        long last_update = 0;
        FILE *tf = fopen(ts_path, "r");
        if (tf) { fscanf(tf, "%ld", &last_update); fclose(tf); }

        RepoPayload *items = NULL; size_t count = 0; char icons_revision[65] = "";
        int have_catalog = fetch_ok || access(cache_path, F_OK) == 0;
        if (have_catalog) {
            char *cached = NULL;
            size_t cached_size = 0;

            if (read_file_text(cache_path, &cached, &cached_size) != 0 || !cached) {
                free(cached); free(sources);
                json_builder_fail(&jb);
                return 0;
            }
            int parsed = parse_repository_payloads(cached, &items, &count);
            if (parsed != 0) {
                free(cached); free(items); free(sources);
                json_builder_fail(&jb);
                return 0;
            }

            update_source_catalog_name(&sources[si], cached, cached_size);

            ensure_icons(sources[si].url, cached, items, count, icons_revision);
            free(cached);
        }

        char id_e[6 * 128], name_e[6 * 256], url_e[6 * 1024];
        json_escape_checked(&jb, sources[si].id, id_e, sizeof(id_e));
        json_escape_checked(&jb, sources[si].name, name_e, sizeof(name_e));
        json_escape_checked(&jb, sources[si].url, url_e, sizeof(url_e));

        if (json_append(&jb, "  {\"id\":\"%s\",\"name\":\"%s\",\"url\":\"%s\",\"last_update\":%ld,\"error\":%s,\"icons_revision\":\"%s\",\"payloads\":[\n",
            id_e, name_e, url_e, last_update, fetch_ok ? "false" : "true", icons_revision) != 0) {
            free(items); break;
        }

        if (have_catalog) {
            int first_payload = 1;
            for (size_t pi = 0; pi < count; pi++) {
                if ((is_pldmgr_name(items[pi].id) ||
                     is_pldmgr_name(items[pi].filename) || is_pldmgr_name(items[pi].name)) &&
                    !repository_self_update_entry_valid(&items[pi], sources[si].url)) continue;

                char id_pe[6 * 128], name_pe[6 * 256], filename_e[6 * 256], desc_e[6 * 1024];
                char ver_e[6 * 64], url_e[6 * 1024], src_id_e[6 * 128], src_name_e[6 * 256];
                char last_upd_e[6 * 64], cat_e[6 * 128], csum_e[6 * 65];
                char auth_e[6 * 128], det_url_e[6 * 1024], rn_e[6 * 2048], icon_e[6 * 128];
                char src_pe[6 * 1024], sd_pe[6 * 1024];

                json_escape_checked(&jb, items[pi].id, id_pe, sizeof(id_pe));
                json_escape_checked(&jb, items[pi].name, name_pe, sizeof(name_pe));
                json_escape_checked(&jb, items[pi].filename, filename_e, sizeof(filename_e));
                json_escape_checked(&jb, items[pi].description, desc_e, sizeof(desc_e));
                json_escape_checked(&jb, items[pi].version, ver_e, sizeof(ver_e));
                json_escape_checked(&jb, items[pi].url, url_e, sizeof(url_e));
                json_escape_checked(&jb, items[pi].source, src_pe, sizeof(src_pe));
                json_escape_checked(&jb, items[pi].source_direct, sd_pe, sizeof(sd_pe));
                json_escape_checked(&jb, items[pi].checksum, csum_e, sizeof(csum_e));
                json_escape_checked(&jb, items[pi].last_update, last_upd_e, sizeof(last_upd_e));
                json_escape_checked(&jb, items[pi].category, cat_e, sizeof(cat_e));
                json_escape_checked(&jb, sources[si].id, src_id_e, sizeof(src_id_e));
                json_escape_checked(&jb, sources[si].name, src_name_e, sizeof(src_name_e));
                json_escape_checked(&jb, items[pi].author, auth_e, sizeof(auth_e));
                json_escape_checked(&jb, items[pi].details_url, det_url_e, sizeof(det_url_e));
                json_escape_checked(&jb, items[pi].release_notes, rn_e, sizeof(rn_e));
                json_escape_checked(&jb, items[pi].icon_key, icon_e, sizeof(icon_e));

                if (json_append(&jb, "%s    {\"id\":\"%s\",\"name\":\"%s\",\"filename\":\"%s\",\"description\":\"%s\","
                    "\"version\":\"%s\",\"checksum\":\"%s\",\"last_update\":\"%s\",\"url\":\"%s\","
                    "\"source\":\"%s\",\"source_direct\":\"%s\","
                    "\"source_id\":\"%s\",\"source_name\":\"%s\",\"category\":\"%s\","
                    "\"author\":\"%s\",\"details_url\":\"%s\",\"release_notes\":\"%s\",\"icon_key\":\"%s\"}",
                    first_payload ? "" : ",\n",
                    id_pe, name_pe, filename_e, desc_e, ver_e, csum_e, last_upd_e, url_e,
                    src_pe, sd_pe,
                    src_id_e, src_name_e, cat_e, auth_e, det_url_e, rn_e, icon_e) != 0) {
                    break;
                }
                first_payload = 0;
            }
            if (!first_payload) {
                json_append(&jb, "\n");
            }

            if (items) free(items);
        }

        if (json_append(&jb, "  ]}%s\n", (si < src_count - 1) ? "," : "") != 0) {
            break;
        }
    }

    json_append(&jb, "]}\n");
    free(sources);
    return jb.pos;
}

size_t sources_multi_repository_list_json(char *buf, size_t size, int force_refresh) {
    pthread_mutex_lock(&repository_cache_mutex);
    size_t result = repository_list_locked(buf, size, force_refresh);
    pthread_mutex_unlock(&repository_cache_mutex);
    return result;
}

/* Resolve the same source for the version list and the install, including
 * legacy default URLs and catalog IDs. Version selection requires a configured source. */
static int resolve_source(const char *source_url, SourceEntry *source) {
    SourceEntry *sources = calloc(MAX_SOURCES, sizeof(SourceEntry));

    if (!sources) {
        return -1;
    }

    int source_count = 0;
    int found = 1;

    if (load_sources(sources, &source_count)) {
        free(sources);
        return -1;
    }

    if (source_url && source_url[0]) {
        found = 0;

        char requested_hash[16];
        slot_source_hash(source_url, requested_hash, sizeof(requested_hash));

        for (int i = 0; i < source_count; i++) {
            if (strcmp(sources[i].url, source_url) == 0 || strcmp(sources[i].id, source_url) == 0) {
                *source = sources[i];
                found = 1;
                break;
            }

            char source_hash[16];
            slot_source_hash(sources[i].url, source_hash, sizeof(source_hash));

            if (strcmp(requested_hash, source_hash) == 0) {
                *source = sources[i];
                found = 1;
                break;
            }
        }

        if (!found) {
            strncpy(source->id, "custom", sizeof(source->id) - 1);
            strncpy(source->name, "Custom Repository", sizeof(source->name) - 1);
            strncpy(source->url, source_url, sizeof(source->url) - 1);
        }
    } else {
        *source = sources[0];
    }

    free(sources);

    return found;
}

static size_t upstream_versions(const RepoPayload *entry, RepoVersion *rows) {
    char api_url[256];

    if (github_versions_url(entry, api_url, sizeof(api_url))) {
        return 0;
    }

    pthread_mutex_lock(&versions_mutex);

    time_t now = time(NULL);
    const char *asset_url = *entry->source_direct ? entry->source_direct : entry->url;

    if (!strcmp(release_cache.asset, asset_url) &&
        now >= release_cache.checked &&
        now - release_cache.checked < 600) {
        size_t count = release_cache.count;

        if (count) {
            memcpy(rows, release_cache.rows, count * sizeof(*rows));
        }

        pthread_mutex_unlock(&versions_mutex);
        return count;
    }

    pthread_mutex_unlock(&versions_mutex);

    size_t count = SIZE_MAX;
    char temp_path[] = BASE_DATA_DIR "/.versions-XXXXXX";
    int file_descriptor = mkstemp(temp_path);

    if (file_descriptor >= 0) {
        char *json = NULL;
        size_t size = 0;

        if (!close(file_descriptor) &&
            !download_to_file_limited(api_url, temp_path, 4 * 1024 * 1024) &&
            !read_file_text(temp_path, &json, &size) &&
            size == strlen(json)) {
            count = github_versions(json, entry, rows);
        }

        free(json);
        remove(temp_path);
    }

    if (count != SIZE_MAX) {
        RepoVersion *cached_versions = count ? malloc(count * sizeof(*rows)) : NULL;

        if (!count || cached_versions) {
            if (count) {
                memcpy(cached_versions, rows, count * sizeof(*rows));
            }

            pthread_mutex_lock(&versions_mutex);
            free(release_cache.rows);
            release_cache.rows = cached_versions;
            release_cache.count = count;
            release_cache.checked = now;
            strcpy(release_cache.asset, asset_url);
            pthread_mutex_unlock(&versions_mutex);
        }
    }

    return count;
}

/* Read the item and its history from the same catalog snapshot. The caller
 * owns *manifest on success. Ordinary installs never request release metadata. */
static int cached_entry(const char *url, const char *id, RepoPayload *entry, char **manifest) {
    char path[512];
    char timestamp_path[512];
    char *json = NULL;

    get_cache_paths(url, path, sizeof(path), timestamp_path, sizeof(timestamp_path));

    size_t size = 0;
    size_t count = 0;
    RepoPayload *items = NULL;

    if (read_file_text(path, &json, &size)) {
        return errno == ENOENT ? SOURCES_LOOKUP_MISSING : SOURCES_LOOKUP_UNAVAILABLE;
    }

    int result = SOURCES_LOOKUP_UNAVAILABLE;

    if (!parse_repository_payloads(json, &items, &count)) {
        result = SOURCES_LOOKUP_MISSING;

        for (size_t i = 0; i < count; i++) {
            if (strcmp(items[i].id, id)) {
                continue;
            }

            *entry = items[i];
            result = SOURCES_LOOKUP_FOUND;
            break;
        }
    }

    free(items);

    if (manifest && result == SOURCES_LOOKUP_FOUND) {
        *manifest = json;
    } else {
        free(json);
    }

    return result;
}

/* Takes ownership of the catalog and releases it before any network call. */
static size_t load_versions(char *manifest, const RepoPayload *entry, RepoVersion **rows) {
    *rows = calloc(MAX_REPO_VERSIONS, sizeof(**rows));

    if (!*rows) {
        free(manifest);
        return SIZE_MAX;
    }

    size_t count = catalog_versions(manifest, entry, *rows);
    free(manifest);

    if (count == SIZE_MAX) {
        count = upstream_versions(entry, *rows);
    }

    return count;
}

static int install_entry(const char *url, const char *id, const char *version, RepoPayload *entry) {
    char *manifest = NULL;
    int result = cached_entry(url, id, entry, version ? &manifest : NULL);

    if (result != SOURCES_LOOKUP_FOUND || !version) {
        return result;
    }

    if (!strcmp(entry->version, version)) {
        free(manifest);
        return SOURCES_LOOKUP_FOUND;
    }

    RepoVersion *rows;
    size_t count = load_versions(manifest, entry, &rows);

    if (count == SIZE_MAX) {
        free(rows);
        return SOURCES_LOOKUP_UNAVAILABLE;
    }

    result = SOURCES_LOOKUP_MISSING;

    for (size_t i = 0; i < count; i++) {
        const RepoVersion *release = &rows[i];

        if (strcmp(release->version, version)) {
            continue;
        }

        strcpy(entry->version, release->version);
        strcpy(entry->filename, release->filename);
        strcpy(entry->url, release->url);
        strcpy(entry->source_direct, release->source_direct);
        strcpy(entry->checksum, release->checksum);
        strcpy(entry->last_update, release->last_update);
        entry->release_notes[0] = 0;
        result = SOURCES_LOOKUP_FOUND;
        break;
    }

    free(rows);

    return result;
}

size_t sources_versions_json(const char *source_url, const char *id, char *buf, size_t size) {
    SourceEntry source = {0};
    char safe_id[128];
    char *manifest = NULL;

    if (!id ||
        slot_slug(id, safe_id, sizeof(safe_id)) ||
        !*safe_id ||
        is_pldmgr_name(safe_id) ||
        resolve_source(source_url, &source) != 1) {
        return json_format(buf, size, "{\"ok\":false}");
    }

    RepoPayload *entry = malloc(sizeof(*entry));

    if (!entry) {
        return 0;
    }

    int lookup = cached_entry(source.url, safe_id, entry, &manifest);

    if (lookup != SOURCES_LOOKUP_FOUND && !sources_ensure_fresh(source.url, 0)) {
        lookup = cached_entry(source.url, safe_id, entry, &manifest);
    }

    if (lookup != SOURCES_LOOKUP_FOUND) {
        free(entry);
        return json_format(buf, size, "{\"ok\":false}");
    }

    RepoVersion *rows;
    size_t count = load_versions(manifest, entry, &rows);
    free(entry);

    if (count == SIZE_MAX) {
        free(rows);
        return json_format(buf, size, "{\"ok\":false}");
    }

    JsonListBuilder builder = { buf, size, 0, 1, 0 };
    json_append(&builder, "{\"ok\":true,\"versions\":[");

    for (size_t i = 0; i < count && !builder.error; i++) {
        char escaped_version[6 * 64];
        char escaped_filename[6 * 256];
        char escaped_date[6 * 64];

        json_escape_checked(&builder, rows[i].version, escaped_version, sizeof(escaped_version));
        json_escape_checked(&builder, rows[i].filename, escaped_filename, sizeof(escaped_filename));
        json_escape_checked(&builder, rows[i].last_update, escaped_date, sizeof(escaped_date));

        json_append(
            &builder,
            "%s{\"version\":\"%s\",\"filename\":\"%s\",\"last_update\":\"%s\",\"checksum\":\"%s\"}",
            i ? "," : "",
            escaped_version,
            escaped_filename,
            escaped_date,
            rows[i].checksum
        );
    }

    free(rows);
    json_append(&builder, "]}");

    return builder.pos;
}

/* One install or update at a time; the payload API reports "busy" instead of waiting. */
static pthread_mutex_t install_mutex = PTHREAD_MUTEX_INITIALIZER;

static int repo_install(const char *source_url, const char *id, const char *version,
                        const char *mode, const char *replace_slot,
                        char *out_json, size_t out_size, int *failure) {
    JsonListBuilder builder = { out_json, out_size, 0, 1, 0 };
    *failure = SOURCES_INSTALL_FAILED;

    if (!slot_mode_valid(mode)) {
        json_append(&builder, "{\"ok\":false,\"message\":\"Invalid storage mode\"}");
        return -1;
    }

    char safe_id[128];
    slot_slug(id, safe_id, sizeof(safe_id));

    if (safe_id[0] == '\0') {
        json_append(&builder, "{\"ok\":false,\"message\":\"Missing payload id\"}");
        return -1;
    }

    SourceEntry source = {0};
    int configured = resolve_source(source_url, &source);

    if (configured < 0) {
        json_append(&builder, "{\"ok\":false,\"message\":\"Failed to read sources\"}");
        return -1;
    }

    if (version && (!configured || !*version || is_pldmgr_name(safe_id))) {
        json_append(&builder, "{\"ok\":false,\"message\":\"Invalid source or version selection\"}");
        return -1;
    }

    int self_update = !strcmp(safe_id, "pldmgr") && is_pldmgr_official_source(source.url);

    if (is_pldmgr_name(safe_id) &&
        (!self_update ||
         (source_url && source_url[0] &&
          !is_pldmgr_official_source(source_url) &&
          strcmp(source_url, source.id)))) {
        json_append(&builder, "{\"ok\":false,\"message\":\"Payload Manager updates require the official repository\"}");
        return -1;
    }

    if (self_update && ((mode && mode[0]) || (replace_slot && replace_slot[0]))) {
        json_append(&builder, "{\"ok\":false,\"message\":\"Self-updates do not support storage modes\"}");
        return -1;
    }

    char source_hash[16];
    slot_source_hash(source.url, source_hash, sizeof(source_hash));

    char target_slot[128];
    slot_repo_key(safe_id, source.url, target_slot, sizeof(target_slot));

    /* Conflict check if mode not specified */
    int is_mode_replace = (mode && strcmp(mode, "replace") == 0);
    int is_mode_keep_both = (mode && strcmp(mode, "keep_both") == 0);

    if (!self_update && !is_mode_replace && !is_mode_keep_both) {
        SlotMeta *existing_slots = NULL;
        size_t existing_count = 0;

        if (slot_list_all(&existing_slots, &existing_count) != 0) {
            json_append(&builder, "{\"ok\":false,\"message\":\"Failed to scan installed slots\"}");
            return -1;
        }

        if (existing_slots) {
            for (size_t i = 0; i < existing_count; i++) {
                if (strcmp(existing_slots[i].kind, SLOT_KIND_REPO) == 0 &&
                    strcmp(existing_slots[i].id, safe_id) == 0 &&
                    strcmp(existing_slots[i].slot_key, target_slot) != 0) {
                    char existing_hash[16];
                    slot_source_hash(existing_slots[i].source_url, existing_hash, sizeof(existing_hash));

                    if (!strcmp(existing_hash, source_hash)) {
                        continue;
                    }

                    /* Conflict found with another source! */
                    char conflict_slot[6 * 128];
                    char conflict_name[6 * 256];
                    char conflict_version[6 * 64];

                    json_escape_checked(&builder, existing_slots[i].slot_key, conflict_slot, sizeof(conflict_slot));
                    json_escape_checked(&builder, existing_slots[i].source_name, conflict_name, sizeof(conflict_name));
                    json_escape_checked(&builder, existing_slots[i].version, conflict_version, sizeof(conflict_version));

                    json_append(
                        &builder,
                        "{\"ok\":false,\"conflict\":{\"slot\":\"%s\",\"source_name\":\"%s\",\"version\":\"%s\"}}",
                        conflict_slot, conflict_name, conflict_version
                    );
                        slot_free_all(existing_slots);
                    return builder.error ? -1 : 0; /* Handled conflict, return 200 JSON with conflict object */
                }
            }

            slot_free_all(existing_slots);
        }
    }

    RepoPayload *entry = calloc(1, sizeof(*entry));

    if (!entry) {
        json_append(&builder, "{\"ok\":false,\"message\":\"Out of memory\"}");
        return -1;
    }

    int refreshed = 0;
    int lookup = install_entry(source.url, safe_id, version, entry);

    if (lookup == SOURCES_LOOKUP_MISSING) {
        sources_ensure_fresh(source.url, 1);
        refreshed = 1;
        lookup = install_entry(source.url, safe_id, version, entry);
    }

    if (lookup != SOURCES_LOOKUP_FOUND) {
        free(entry);

        if (lookup == SOURCES_LOOKUP_MISSING) {
            *failure = SOURCES_INSTALL_NOT_IN_CATALOG;
        }

        json_append(&builder, "{\"ok\":false,\"message\":\"%s\"}",
                    lookup == SOURCES_LOOKUP_UNAVAILABLE ? "Repository unavailable" :
                    version ? "Selected version unavailable" : "Payload no longer in repository");
        return -1;
    }

    /* Block installing pldmgr as a payload */
    if (!self_update && (is_pldmgr_name(safe_id) ||
                         is_pldmgr_name(entry->id) ||
                         is_pldmgr_name(entry->filename) ||
                         is_pldmgr_name(entry->name))) {
        free(entry);
        json_append(&builder,
                 "{\"ok\":false,\"message\":\"Payload Manager cannot be installed as a payload\"}");
        return -1;
    }

    /* Validate filename */
    if (entry->filename[0] == '\0' || strstr(entry->filename, "/") || strstr(entry->filename, "..")) {
        free(entry);
        json_append(&builder, "{\"ok\":false,\"message\":\"Invalid payload filename in repository\"}");
        return -1;
    }

    const char *extension = strrchr(entry->filename, '.');

    if (!extension || (strcasecmp(extension, ".elf") != 0 && strcasecmp(extension, ".bin") != 0)) {
        free(entry);
        json_append(&builder, "{\"ok\":false,\"message\":\"Unsupported file extension in repository\"}");
        return -1;
    }

    /* Download into a unique private file, never an installed slot. */
    if (ensure_dir_recursive(PAYLOADS_STORAGE_DIR)) {
        free(entry);
        json_append(&builder, "{\"ok\":false,\"message\":\"Failed to create storage directory\"}");
        return -1;
    }

    char part_path[768];
    snprintf(part_path, sizeof(part_path), "%s/.download-XXXXXX", PAYLOADS_STORAGE_DIR);
    int part_fd = mkstemp(part_path);

    if (part_fd < 0) {
        free(entry);
        json_append(&builder, "{\"ok\":false,\"message\":\"Failed to stage download\"}");
        return -1;
    }

    if (close(part_fd)) {
        remove(part_path);
        free(entry);
        json_append(&builder, "{\"ok\":false,\"message\":\"Failed to close staging file\"}");
        return -1;
    }

    /* At most two attempts. Every entry, including a refreshed replacement,
     * is validated before downloading and verifies its own supplied checksum. */
    int installed_bytes_verified = 0;

    for (int attempt = 0; attempt < 2; attempt++) {
        if ((self_update
                 ? repository_self_update_entry_valid(entry, source.url)
                 : repository_entry_valid(entry)) &&
            download_to_file(entry->url, part_path) == 0) {
            char calculated_checksum[65];

            if (!entry->checksum[0] ||
                (!compute_sha256_file(part_path, calculated_checksum) &&
                 !strcasecmp(calculated_checksum, entry->checksum))) {
                installed_bytes_verified = 1;
                break;
            }
        }

        if (refreshed || attempt == 1 || sources_ensure_fresh(source.url, 1)) {
            break;
        }

        refreshed = 1;

        if (install_entry(source.url, safe_id, version, entry) != SOURCES_LOOKUP_FOUND) {
            break;
        }
    }

    if (!installed_bytes_verified) {
        free(entry);
        remove(part_path);
        *failure = SOURCES_INSTALL_DOWNLOAD_FAILED;
        json_append(&builder, "{\"ok\":false,\"message\":\"Download or integrity verification failed\"}");
        return -1;
    }

    if (self_update) {
        int result = repository_install_self_update(entry, source.url, part_path);
        free(entry);
        remove(part_path);

        if (result) {
            json_append(
                &builder,
                "{\"ok\":false,\"message\":\"Self-update must be a newer versioned ELF matching the repository\"}"
            );
            return -1;
        }

        json_append(
            &builder,
            "{\"ok\":true,\"self_update\":true,\"restart_required\":true,\"refreshed\":%s}",
            refreshed ? "true" : "false"
        );
        return builder.error ? -1 : 0;
    }

    /* Write meta.json */
    SlotMeta *meta = (SlotMeta *)calloc(1, sizeof(SlotMeta));

    if (!meta) {
        free(entry);
        remove(part_path);
        json_append(&builder, "{\"ok\":false,\"message\":\"Out of memory\"}");
        return -1;
    }

    meta->schema = PAYLOAD_SLOT_SCHEMA;
    strcpy(meta->kind, SLOT_KIND_REPO);
    strncpy(meta->slot_key, target_slot, sizeof(meta->slot_key) - 1);
    strncpy(meta->filename, entry->filename, sizeof(meta->filename) - 1);

    time_t now = time(NULL);
    struct tm installed_time;
    localtime_r(&now, &installed_time);
    strftime(meta->installed_at, sizeof(meta->installed_at), "%Y-%m-%dT%H:%M:%S%z", &installed_time);

    strncpy(meta->id, safe_id, sizeof(meta->id) - 1);
    strncpy(meta->source_url, source.url, sizeof(meta->source_url) - 1);
    strncpy(meta->source_name, source.name, sizeof(meta->source_name) - 1);
    strncpy(meta->name, entry->name, sizeof(meta->name) - 1);
    strncpy(meta->version, entry->version, sizeof(meta->version) - 1);
    strncpy(meta->checksum, entry->checksum, sizeof(meta->checksum) - 1);
    strncpy(meta->last_update, entry->last_update, sizeof(meta->last_update) - 1);
    strncpy(meta->url, entry->url, sizeof(meta->url) - 1);
    strncpy(meta->source, entry->source, sizeof(meta->source) - 1);
    strncpy(meta->source_direct, entry->source_direct, sizeof(meta->source_direct) - 1);
    strncpy(meta->category, entry->category, sizeof(meta->category) - 1);
    strncpy(meta->description, entry->description, sizeof(meta->description) - 1);
    strncpy(meta->author, entry->author, sizeof(meta->author) - 1);
    strncpy(meta->details_url, entry->details_url, sizeof(meta->details_url) - 1);

    char committed_slot[128];
    /* An omitted mode preserves the established reinstall/update behavior;
     * explicit new is exclusive, and keep_both also works within one source. */
    const char *commit_mode = mode && mode[0] ? mode : "replace";
    int committed = slot_commit_file(
        target_slot,
        part_path,
        commit_mode,
        meta,
        !is_mode_replace && !is_mode_keep_both,
        committed_slot, sizeof(committed_slot)
    );

    free(meta);
    remove(part_path);

    if (committed) {
        free(entry);
        json_append(&builder, "{\"ok\":false,\"message\":\"Storage commit failed (conflict or I/O error)\"}");
        return -1;
    }

    snprintf(target_slot, sizeof(target_slot), "%s", committed_slot);
    int old_cleanup_failed = 0;
    /* Retire a conflicting source only after the new slot is usable. */
    if (is_mode_replace && replace_slot && replace_slot[0] && strcmp(replace_slot, target_slot)) {
        int autoload_result = pldmgr_autoload_update_config_entry(replace_slot, target_slot);
        int favorites_result = pldmgr_favorites_update_entry(replace_slot, target_slot);

        if (autoload_result || favorites_result || slot_delete(replace_slot)) {
            old_cleanup_failed = 1;
            pldmgr_log("[PLDMGR] New repository slot committed; old slot cleanup incomplete: %s\n", replace_slot);
        }
    }

    char escaped_slot[6 * 128];
    char escaped_id[6 * 128];
    char escaped_version[6 * 64];
    char escaped_filename[6 * 256];

    json_escape_checked(&builder, target_slot, escaped_slot, sizeof(escaped_slot));
    json_escape_checked(&builder, safe_id, escaped_id, sizeof(escaped_id));
    json_escape_checked(&builder, entry->version, escaped_version, sizeof(escaped_version));
    json_escape_checked(&builder, entry->filename, escaped_filename, sizeof(escaped_filename));

    json_append(&builder,
        "{\"ok\":true,\"slot\":\"%s\",\"id\":\"%s\",\"version\":\"%s\",\"filename\":\"%s\",\"refreshed\":%s%s}",
        escaped_slot, escaped_id, escaped_version, escaped_filename, refreshed ? "true" : "false",
        old_cleanup_failed ? ",\"warning\":\"New payload installed; previous slot cleanup incomplete\"" : "");

    pldmgr_log("[PLDMGR] Repo install success: slot=%s id=%s ver=%s\n", target_slot, id, entry->version);
    free(entry);

    return builder.error ? -1 : 0;
}

int sources_repo_install(const char *source_url, const char *id,
                         const char *mode, const char *replace_slot,
                         char *out_json, size_t out_size) {
    return sources_repo_install_version(source_url, id, NULL, mode, replace_slot, out_json, out_size);
}

int sources_repo_install_version(const char *source_url, const char *id, const char *version,
                                 const char *mode, const char *replace_slot,
                                 char *out_json, size_t out_size) {
    int failure;

    pthread_mutex_lock(&install_mutex);

    int result = repo_install(source_url, id, version, mode, replace_slot,
                              out_json, out_size, &failure);

    pthread_mutex_unlock(&install_mutex);

    return result;
}

int sources_repo_install_nowait(const char *source_url, const char *id,
                                const char *mode, const char *replace_slot,
                                char *out_json, size_t out_size, int *failure) {
    if (pthread_mutex_trylock(&install_mutex)) {
        if (out_size) {
            out_json[0] = '\0';
        }
        *failure = SOURCES_INSTALL_BUSY;
        return -1;
    }

    int result = repo_install(source_url, id, NULL, mode, replace_slot,
                              out_json, out_size, failure);

    pthread_mutex_unlock(&install_mutex);

    return result;
}

/* ── Payload API helpers ───────────────────────────────────── */

int sources_find_configured(const char *source_url, char *url, size_t url_size,
                            char *name, size_t name_size) {
    if (!source_url || !source_url[0] || !url || !url_size || !name || !name_size) return -1;
    /* Copies installed from the old official catalog belong to the official source. */
    const char *wanted = is_legacy_official_repo_url(source_url) ? REPOSITORY_SOURCE_URL : source_url;
    char wanted_hash[16];
    if (slot_source_hash(wanted, wanted_hash, sizeof(wanted_hash))) return -1;
    SourceEntry *sources = calloc(MAX_SOURCES, sizeof(SourceEntry));
    if (!sources) return -2;
    int count = 0, result = -1;
    if (load_sources(sources, &count)) { free(sources); return -2; }
    for (int i = 0; i < count && result; i++) {
        char hash[16];
        if (slot_source_hash(sources[i].url, hash, sizeof(hash)) || strcmp(hash, wanted_hash)) continue;
        if (strlen(sources[i].url) >= url_size) break;
        strcpy(url, sources[i].url);
        snprintf(name, name_size, "%s", sources[i].name);
        result = 0;
    }
    free(sources);
    return result;
}

int sources_catalog_lookup(const char *url, const char *id, int refresh, SourcesCatalogLookup *out) {
    if (!url || !url[0] || !id || !id[0] || !out) {
        return SOURCES_LOOKUP_UNAVAILABLE;
    }

    memset(out, 0, sizeof(*out));

    char cache_path[512];
    char timestamp_path[512];
    get_cache_paths(url, cache_path, sizeof(cache_path), timestamp_path, sizeof(timestamp_path));

    pthread_mutex_lock(&repository_cache_mutex);

    long checked = 0;
    FILE *timestamp_file = fopen(timestamp_path, "r");

    if (timestamp_file) {
        if (fscanf(timestamp_file, "%ld", &checked) != 1) {
            checked = 0;
        }

        fclose(timestamp_file);
    }

    long now = (long)time(NULL);
    int force = refresh && (now < checked || now - checked >= SOURCES_FORCED_REFRESH_MIN_SECONDS);

    /* A failed refresh keeps the previous cache; report it instead of hiding it. */
    out->stale = ensure_catalog_fresh(url, force) != 0;

    timestamp_file = fopen(timestamp_path, "r");

    if (timestamp_file) {
        if (fscanf(timestamp_file, "%ld", &checked) != 1) {
            checked = 0;
        }

        fclose(timestamp_file);
    }

    out->checked_at = checked;

    int result = access(cache_path, F_OK)
        ? SOURCES_LOOKUP_UNAVAILABLE
        : cached_entry(url, id, &out->entry, NULL);

    pthread_mutex_unlock(&repository_cache_mutex);

    return result;
}
