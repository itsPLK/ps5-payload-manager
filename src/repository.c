#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>
#include <curl/curl.h>
#include <stdint.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include "sha256.h"
#include "utils.h"

#include "repository.h"
#include "collection_helpers.h"
#include "sources.h"
#include "slot.h"
#include "json_helpers.h"
#include "pldmgr.h"
#include "assets_cacert_pem.h"

/* ── cURL download helper ──────────────────────────────────── */

typedef struct { FILE *file; size_t bytes, limit; } DownloadOutput;
static size_t write_data(void *ptr, size_t size, size_t nmemb, void *context) {
    DownloadOutput *out = context;
    if (size && nmemb > SIZE_MAX / size) return 0;
    size_t bytes = size * nmemb;
    if (bytes > out->limit - out->bytes) return 0;
    size_t written = fwrite(ptr, 1, bytes, out->file);
    out->bytes += written;
    return written;
}

int download_to_file_with_url_policy(const char *url, const char *out_path, size_t limit,
                                    int (*url_allowed)(const char *)) {
    if (!url || !out_path || !limit ||
        (strncasecmp(url, "https://", 8) && strncasecmp(url, "http://", 7)) ||
        (url_allowed && !url_allowed(url))) return -1;
    FILE *fp = fopen(out_path, "wb");
    if (!fp) return -1;
    CURL *curl = curl_easy_init();
    CURLcode res = CURLE_FAILED_INIT;
    char *redirect = NULL;
    DownloadOutput output = { fp, 0, limit };
    if (curl) {
#define SET_OPTION(option, value) do { res = curl_easy_setopt(curl, option, value); if (res != CURLE_OK) goto finished; } while (0)
        SET_OPTION(CURLOPT_URL, url);
        SET_OPTION(CURLOPT_NOSIGNAL, 1L);
        SET_OPTION(CURLOPT_CONNECTTIMEOUT, strcmp(url, REPOSITORY_SOURCE_URL) ? 10L : 3L);
        SET_OPTION(CURLOPT_TIMEOUT, strcmp(url, REPOSITORY_SOURCE_URL) ? 60L : 5L);
        SET_OPTION(CURLOPT_WRITEFUNCTION, write_data);
        SET_OPTION(CURLOPT_WRITEDATA, &output);
        SET_OPTION(CURLOPT_USERAGENT, "pldmgr/1.0");
        struct curl_blob blob = { (void *)assets_cacert_pem, assets_cacert_pem_len, CURL_BLOB_COPY };
        SET_OPTION(CURLOPT_CAINFO_BLOB, &blob);
        SET_OPTION(CURLOPT_SSL_VERIFYPEER, 1L);
        SET_OPTION(CURLOPT_SSL_VERIFYHOST, 2L);
        SET_OPTION(CURLOPT_FOLLOWLOCATION, url_allowed ? 0L : 1L);
        SET_OPTION(CURLOPT_MAXREDIRS, 5L);
        SET_OPTION(CURLOPT_MAXFILESIZE_LARGE, (curl_off_t)limit);
#if LIBCURL_VERSION_NUM >= 0x075500
        SET_OPTION(CURLOPT_PROTOCOLS_STR, "http,https");
        SET_OPTION(CURLOPT_REDIR_PROTOCOLS_STR, strncasecmp(url, "https://", 8) ? "http,https" : "https");
#else
        SET_OPTION(CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
        SET_OPTION(CURLOPT_REDIR_PROTOCOLS, strncasecmp(url, "https://", 8) ? (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS) : (long)CURLPROTO_HTTPS);
#endif
        for (int hop = 0; ; hop++) {
            res = curl_easy_perform(curl);
            if (res != CURLE_OK) break;
            long status = 0;
            res = curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
            if (res != CURLE_OK || status == 200) break;
            char *next = NULL;
            if (!url_allowed || hop >= 5 || status < 300 || status >= 400 ||
                curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &next) != CURLE_OK ||
                !next || !url_allowed(next)) {
                res = CURLE_HTTP_RETURNED_ERROR;
                break;
            }
            char *copy = strdup(next);
            if (!copy) { res = CURLE_OUT_OF_MEMORY; break; }
            free(redirect);
            redirect = copy;
            if (fflush(fp) || ftruncate(fileno(fp), 0) || fseek(fp, 0, SEEK_SET)) {
                res = CURLE_WRITE_ERROR;
                break;
            }
            output.bytes = 0;
            SET_OPTION(CURLOPT_URL, redirect);
        }
finished:
        if (res != CURLE_OK) pldmgr_log("[PLDMGR] Verified download failed: %s (%s)\n",
                                       url_allowed ? "GitHub payload" : url, curl_easy_strerror(res));
        curl_easy_cleanup(curl);
#undef SET_OPTION
    }
    free(redirect);
    int failed = res != CURLE_OK || ferror(fp);
    if (fflush(fp)) failed = 1;
    if (!failed && fsync(fileno(fp))) failed = 1;
    if (fclose(fp)) failed = 1;
    if (failed) { remove(out_path); return -1; }
    return 0;
}

int download_to_file_limited(const char *url, const char *out_path, size_t limit) {
    return download_to_file_with_url_policy(url, out_path, limit, NULL);
}

int download_to_file(const char *url, const char *out_path) {
    return download_to_file_limited(url, out_path, PLDMGR_PAYLOAD_DOWNLOAD_LIMIT);
}

int repository_checksum_valid(const char *checksum) {
    if (!checksum) return 0;
    if (!checksum[0]) return 1; /* Missing/empty remains optional. */
    if (strlen(checksum) != 64) return 0;
    for (size_t i = 0; i < 64; i++)
        if (!((checksum[i] >= '0' && checksum[i] <= '9') ||
              (checksum[i] >= 'a' && checksum[i] <= 'f') ||
              (checksum[i] >= 'A' && checksum[i] <= 'F'))) return 0;
    return 1;
}
int repository_entry_valid(const RepoPayload *entry) {
    if (!entry || !entry->filename[0] || entry->filename[0] == '.' ||
        strchr(entry->filename, '/') || strstr(entry->filename, "..") ||
        is_pldmgr_name(entry->id) || is_pldmgr_name(entry->name) || is_pldmgr_name(entry->filename) ||
        !repository_checksum_valid(entry->checksum)) return 0;
    const char *ext = strrchr(entry->filename, '.');
    return ext && (!strcasecmp(ext, ".elf") || !strcasecmp(ext, ".bin"));
}

/* ── JSON parsing ──────────────────────────────────────────── */

static const char *skip_top_level_wrapper(const char *json) {
    const char *p = json;
    int in_string = 0, escaped = 0;

    while (*p && isspace((unsigned char)*p)) p++;
    if (*p != '{') return json;

    const char *q = p + 1;
    int depth = 1, is_wrapper = 0;

    while (*q && depth > 0) {
        if (in_string) {
            if (escaped) escaped = 0;
            else if (*q == '\\') escaped = 1;
            else if (*q == '"') in_string = 0;
        } else {
            if (*q == '"') {
                in_string = 1;
                if (depth == 1 && strncmp(q, "\"payloads\"", 10) == 0) {
                    is_wrapper = 1;
                    break;
                }
            } else if (*q == '{') depth++;
            else if (*q == '}' && --depth == 0) break;
        }
        q++;
    }

    if (is_wrapper) return p + 1;
    return json;
}

static const char *find_next_object_start(const char *p) {
    int in_string = 0, escaped = 0;

    while (*p) {
        if (in_string) {
            if (escaped) escaped = 0;
            else if (*p == '\\') escaped = 1;
            else if (*p == '"') in_string = 0;
        } else {
            if (*p == '"') in_string = 1;
            else if (*p == '{') return p;
        }
        p++;
    }
    return NULL;
}

int parse_repository_payloads(const char *json, RepoPayload **out_items, size_t *out_count) {
    const char *p;
    RepoPayload *items = NULL;
    size_t count = 0, capacity = 0;

    if (!out_items || !out_count) return -1;
    *out_items = NULL;
    *out_count = 0;

    if (!json || strnlen(json, 16 * 1024 * 1024 + 1) > 16 * 1024 * 1024) return -1;
    p = skip_top_level_wrapper(json);
    if (!p) return 0;

    while ((p = find_next_object_start(p)) != NULL) {
        const char *end = p + 1;
        int depth = 1, in_string = 0, escaped = 0;

        while (*end && depth > 0) {
            if (in_string) {
                if (escaped) escaped = 0;
                else if (*end == '\\') escaped = 1;
                else if (*end == '"') in_string = 0;
            } else {
                if (*end == '"') in_string = 1;
                else if (*end == '{') depth++;
                else if (*end == '}') depth--;
            }
            if (depth > 0) end++;
        }

        if (!*end && depth > 0) { free(items); return -1; }

        RepoPayload entry;
        RepoPayload *item = &entry;

        memset(item, 0, sizeof(*item));
        if (json_extract_string(p, end + 1, "name", item->name, sizeof(item->name)) != 0 ||
            json_extract_string(p, end + 1, "filename", item->filename, sizeof(item->filename)) != 0 ||
            json_extract_string(p, end + 1, "url", item->url, sizeof(item->url)) != 0) {
            p = end + 1;
            continue;
        }

        /* Extract id or fallback to slug(name) */
        json_extract_string(p, end + 1, "id", item->id, sizeof(item->id));
        if (item->id[0] == '\0') {
            slot_slug(item->name, item->id, sizeof(item->id));
        }

        json_extract_string(p, end + 1, "source", item->source, sizeof(item->source));
        json_extract_string(p, end + 1, "source_direct", item->source_direct, sizeof(item->source_direct));
        json_extract_string_prefix(p, end + 1, "description", item->description, sizeof(item->description));
        json_extract_string(p, end + 1, "last_update", item->last_update, sizeof(item->last_update));
        json_extract_string(p, end + 1, "version", item->version, sizeof(item->version));
        int checksum_result = json_extract_string(p, end + 1, "checksum", item->checksum, sizeof(item->checksum));
        /* A supplied oversized/non-string hash must not turn into an absent,
         * optional checksum after extraction fails. Hex validation is separate. */
        if ((checksum_result != JSON_STRING_OK && checksum_result != JSON_STRING_MISSING) ||
            !repository_checksum_valid(item->checksum)) {
            p = end + 1;
            continue;
        }
        json_extract_string(p, end + 1, "author", item->author, sizeof(item->author));
        json_extract_string(p, end + 1, "details_url", item->details_url, sizeof(item->details_url));

        int notes_result = json_extract_string_prefix(p, end + 1, "release_notes",
                                                     item->release_notes, sizeof(item->release_notes));
        if (notes_result == JSON_STRING_TRUNCATED) {
            size_t length = strlen(item->release_notes);
            if (length > sizeof(item->release_notes) - 4) length = sizeof(item->release_notes) - 4;
            while (length && ((unsigned char)item->release_notes[length] & 0xc0) == 0x80) length--;
            strcpy(item->release_notes + length, "...");
        }

        json_extract_string(p, end + 1, "icon_key", item->icon_key, sizeof(item->icon_key));

        if (json_extract_string(p, end + 1, "category", item->category, sizeof(item->category)) != 0 ||
            strlen(item->category) == 0) {
            strncpy(item->category, "Uncategorized", sizeof(item->category) - 1);
        }

        RepoPayload *tmp = (RepoPayload *)collection_reserve(items, &capacity, count + 1, sizeof(RepoPayload));
        if (!tmp) {
            free(items);
            return -1;
        }
        items = tmp;
        items[count] = *item;
        count++;
        p = end + 1;
    }

    *out_items = items;
    *out_count = count;
    return 0;
}

int repository_ensure_fresh(int force_refresh) {
    return sources_ensure_fresh(REPOSITORY_SOURCE_URL, force_refresh);
}

size_t repository_list_json(char *json_buf, size_t buf_size, int force_refresh) {
    return sources_multi_repository_list_json(json_buf, buf_size, force_refresh);
}


/* Self-updates deliberately retain the pre-slot layout: old launchers scan it. */
static pthread_mutex_t self_update_mutex = PTHREAD_MUTEX_INITIALIZER;

static int self_version_valid(const char *version) {
    const char *p = version;
    if (!p) return 0;
    if (*p == 'v' || *p == 'V') p++;
    /* Stable major.minor.patch releases are understood by every old launcher. */
    for (int part = 0; part < 3; part++) {
        int digits = 0;
        while (*p >= '0' && *p <= '9') { p++; if (++digits > 9) return 0; }
        if (!digits) return 0;
        if (part < 2 && *p++ != '.') return 0;
    }
    return *p == '\0';
}

int repository_self_update_entry_valid(const RepoPayload *entry, const char *source_url) {
    if (!entry || !is_pldmgr_official_source(source_url) || strcmp(entry->id, "pldmgr") ||
        !is_pldmgr_name(entry->filename) || strchr(entry->filename, '/') ||
        strchr(entry->filename, '\\') || strstr(entry->filename, "..") ||
        !self_version_valid(entry->version) || !entry->checksum[0] ||
        !repository_checksum_valid(entry->checksum)) return 0;
    const char *ext = strrchr(entry->filename, '.');
    return ext && (!strcasecmp(ext, ".elf") || !strcasecmp(ext, ".bin"));
}

int repository_self_update_version_fd(int fd, char *version, size_t size) {
    struct stat st;
    unsigned char magic[4];
    if (!version || !size) return -1;
    version[0] = 0;
    if (fstat(fd, &st) || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
        (uint64_t)st.st_size > PLDMGR_PAYLOAD_DOWNLOAD_LIMIT ||
        pread(fd, magic, 4, 0) != 4 || memcmp(magic, "\177ELF", 4)) return -1;
    /* Overlap covers a marker and its complete, bounded version across chunks. */
    char buffer[8192 + 74];
    size_t carry = 0;
    off_t offset = 0;
    while (offset < st.st_size) {
        ssize_t n = pread(fd, buffer + carry, 8192, offset);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return -1;
        size_t used = carry + (size_t)n;
        for (size_t i = 0; i + 11 < used; i++) {
            if (memcmp(buffer + i, "PLDMGR_VER:", 11)) continue;
            const char *v = buffer + i + 11;
            size_t available = used - i - 11;
            const char *end = memchr(v, 0, available < 64 ? available : 64);
            if (!end || (size_t)(end - v) >= size || *v < '0' || *v > '9' || !self_version_valid(v)) continue;
            strcpy(version, v);
            return 0;
        }
        offset += n;
        carry = used < 74 ? used : 74;
        memmove(buffer, buffer + used - carry, carry);
    }
    return -1;
}

static int check_self_update(char *out_path, size_t size, char *version, size_t version_size) {
    if (!out_path || !size || !version || version_size < 64) return 0;
    out_path[0] = 0;
    snprintf(version, version_size, "%s", MENU_VERSION);
    DIR *root = opendir(PAYLOADS_STORAGE_DIR);
    if (!root) return 0;
    struct dirent *dir;
    while ((dir = readdir(root))) {
        if (strcasecmp(dir->d_name, "pldmgr") && strcasecmp(dir->d_name, "payload-manager")) continue;
        char folder[768];
        snprintf(folder, sizeof(folder), "%s/%s", PAYLOADS_STORAGE_DIR, dir->d_name);
        DIR *d = opendir(folder);
        if (!d) continue;
        struct dirent *file;
        while ((file = readdir(d))) {
            char path[1024], candidate[64];
            snprintf(path, sizeof(path), "%s/%s", folder, file->d_name);
            int fd = slot_open_self_update(path);
            if (fd < 0) continue;
            int valid = repository_self_update_version_fd(fd, candidate, sizeof(candidate));
            close(fd);
            if (!valid && slot_version_compare(candidate, version) > 0 && strlen(path) < size) {
                strcpy(version, candidate);
                strcpy(out_path, path);
            }
        }
        closedir(d);
    }
    closedir(root);
    return out_path[0] != 0;
}

int repository_check_self_update(char *out_path, size_t size, char *version, size_t version_size) {
    pthread_mutex_lock(&self_update_mutex);
    int found = check_self_update(out_path, size, version, version_size);
    pthread_mutex_unlock(&self_update_mutex);
    return found;
}

int repository_install_self_update(const RepoPayload *entry, const char *source_url, const char *part_path) {
    if (!repository_self_update_entry_valid(entry, source_url)) return -1;
    int fd = open(part_path, O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) return -1;
    char version[64], hash[65];
    int invalid = repository_self_update_version_fd(fd, version, sizeof(version)) ||
        slot_version_compare(version, entry->version) ||
        slot_version_compare(version, MENU_VERSION) <= 0 ||
        compute_sha256_file(part_path, hash) || strcasecmp(hash, entry->checksum) || fsync(fd);
    close(fd);
    if (invalid) return -1;
    pthread_mutex_lock(&self_update_mutex);
    char previous[1024], pending[64];
    check_self_update(previous, sizeof(previous), pending, sizeof(pending));
    int result = -1;
    if (slot_version_compare(version, pending) <= 0) goto done;
    const char *folder = PAYLOADS_STORAGE_DIR "/pldmgr";
    if (mkdir(folder, 0755) && errno != EEXIST) goto done;
    int parent_fd = open(PAYLOADS_STORAGE_DIR, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (parent_fd < 0) goto done;
    int parent_sync = fsync(parent_fd);
    close(parent_fd);
    if (parent_sync) goto done;
    int dir_fd = open(folder, O_RDONLY | O_DIRECTORY | O_NOFOLLOW);
    if (dir_fd < 0) goto done;
    const char *v = version + (version[0] == 'v' || version[0] == 'V');
    char filename[128];
    snprintf(filename, sizeof(filename), "pldmgr_v%s.elf", v);
    if (renameat(AT_FDCWD, part_path, dir_fd, filename)) { close(dir_fd); goto done; }
    result = 0; /* Publication succeeded. Retain previous files if syncing fails. */
    if (fsync(dir_fd)) {
        pldmgr_log("[PLDMGR] Self-update published; directory sync failed.\n");
    } else {
        int scan_fd = dup(dir_fd);
        DIR *d = scan_fd >= 0 ? fdopendir(scan_fd) : NULL;
        if (!d && scan_fd >= 0) close(scan_fd);
        struct dirent *file;
        while (d && (file = readdir(d))) {
            const char *ext = strrchr(file->d_name, '.');
            if (strcmp(file->d_name, filename) && is_pldmgr_name(file->d_name) && ext &&
                (!strcasecmp(ext, ".elf") || !strcasecmp(ext, ".bin"))) {
                if (unlinkat(dir_fd, file->d_name, 0))
                    pldmgr_log("[PLDMGR] Could not remove previous self-update: %s\n", file->d_name);
            }
        }
        if (d) closedir(d);
        if (fsync(dir_fd)) pldmgr_log("[PLDMGR] Self-update cleanup sync failed.\n");
    }
    close(dir_fd);
done:
    pthread_mutex_unlock(&self_update_mutex);
    return result;
}
