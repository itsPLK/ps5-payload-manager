/* Public payload API, /api/v1/. PAYLOAD_API.md is the contract; keep the
 * error codes, fields and HTTP statuses here in step with it. */
#include "payload_api.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "json_helpers.h"
#include "notification.h"
#include "pldmgr.h"
#include "ps5_launcher.h"
#include "repository.h"
#include "slot.h"
#include "sources.h"
#include "update_rules.h"
#include "utils.h"

/* sources_repo_install output: a short status object. */
#define SMALL_INSTALL_RESPONSE 4096

static int serialization_error(char *out, size_t size) {
    return payload_api_error("internal_error", "Response too large", out, size);
}

int payload_api_info(int enabled, char *out, size_t size) {
    if (!json_format(out, size, "{\"ok\":true,\"version\":\"%s\",\"api\":%d,\"enabled\":%s}",
                     MENU_VERSION, PAYLOAD_API_LEVEL, enabled ? "true" : "false"))
        return serialization_error(out, size);
    return 200;
}

/* ── Parameters ───────────────────────────────────────────── */

/* Catalog ids are already normalized ([a-z0-9._-]); reject anything else
 * instead of guessing, so callers learn the right id. Returns an HTTP status
 * (0 when valid). */
static int check_id(const char *id, char *out, size_t size) {
    char normalized[128];
    if (!id || !id[0] || strlen(id) >= sizeof(normalized))
        return payload_api_error("bad_request", "Missing or too long id", out, size);
    slot_slug(id, normalized, sizeof(normalized));
    if (strcmp(normalized, id)) {
        char message[256];
        snprintf(message, sizeof(message), "Invalid id; catalog ids look like \"%s\"", normalized);
        return payload_api_error("bad_request", message, out, size);
    }
    if (is_pldmgr_name(id))
        return payload_api_error("not_allowed", "Payload Manager can't be managed through the API", out, size);
    return 0;
}

/* Exactly one of id/slot. */
static int check_target(const char *id, const char *slot, char *out, size_t size) {
    if ((id != NULL) == (slot != NULL))
        return payload_api_error("bad_request", "Pass either id or slot", out, size);
    if (id) return check_id(id, out, size);
    if (!slot[0] || strlen(slot) >= 128)
        return payload_api_error("bad_request", "Missing or too long slot", out, size);
    return 0;
}

static int is_repo(const SlotMeta *m) { return !strcmp(m->kind, SLOT_KIND_REPO); }

static int is_manager(const SlotMeta *m) {
    return is_pldmgr_name(m->id) || is_pldmgr_name(m->filename) || is_pldmgr_name(m->name);
}

/* A local copy "matches" an id when its file name reduces to the same key.
 * This is a guess; such copies are reported but never updated. */
static int local_matches(const SlotMeta *m, const char *id) {
    if (is_repo(m) || !m->filename[0]) return 0;
    char from_file[128], from_id[128];
    if (slot_local_key(m->filename, from_file, sizeof(from_file)) ||
        slot_local_key(id, from_id, sizeof(from_id))) return 0;
    return !strcmp(from_file, from_id);
}

/* Resolve id/slot to one installed copy. Returns 0, or an HTTP status with an
 * error body. An id resolves to catalog copies only; when it matches nothing
 * but local copies, update says local_slot and launch says not_installed. */
static int resolve(const char *id, const char *slot, int for_update,
                   SlotMeta *found, char *out, size_t size) {
    SlotMeta *slots = NULL; size_t count = 0;
    if (slot_list_all(&slots, &count))
        return payload_api_error("internal_error", "Failed to read installed payloads", out, size);
    int status = 0;
    size_t matches = 0, local = 0;
    for (size_t i = 0; i < count; i++) {
        if (slot) {
            if (!strcmp(slots[i].slot_key, slot)) { *found = slots[i]; matches = 1; break; }
        } else if (is_repo(&slots[i]) && !strcmp(slots[i].id, id)) {
            if (!matches++) *found = slots[i];
        } else if (local_matches(&slots[i], id)) {
            local++;
        }
    }
    slot_free_all(slots);
    if (!matches)
        status = id && for_update && local
            ? payload_api_error("local_slot", "Only an uploaded or USB-imported copy is installed; it has no catalog to update from", out, size)
            : payload_api_error("not_installed", "Payload is not installed", out, size);
    else if (matches > 1)
        status = payload_api_error("ambiguous_slot", "Several copies are installed; pass slot= from status", out, size);
    else if (is_manager(found))
        status = payload_api_error("not_allowed", "Payload Manager can't be managed through the API", out, size);
    else if (for_update && !is_repo(found))
        status = payload_api_error("local_slot", "This copy was uploaded or imported from USB; it has no catalog to update from", out, size);
    return status;
}

static void format_time(long t, char out[32]) {
    out[0] = '\0';
    if (t <= 0) return;
    time_t value = (time_t)t;
    struct tm tm;
    if (gmtime_r(&value, &tm)) strftime(out, 32, "%Y-%m-%dT%H:%M:%SZ", &tm);
}

/* ── status ───────────────────────────────────────────────── */

typedef struct {
    char url[1024];        /* the slots' source_url this answer is for */
    char name[256];        /* configured source name */
    int configured;        /* 0 removed, 1 configured, -1 sources unreadable */
    int lookup;            /* SOURCES_LOOKUP_* */
    SourcesCatalogLookup result;
} SourceAnswer;

int payload_api_status(const char *id, const char *refresh, char *out, size_t size) {
    int status = check_id(id, out, size);
    if (status) return status;
    if (refresh && strcmp(refresh, "0") && strcmp(refresh, "1"))
        return payload_api_error("bad_request", "refresh must be 0 or 1", out, size);
    int force = refresh && !strcmp(refresh, "1");

    SlotMeta *slots = NULL; size_t count = 0;
    if (slot_list_all(&slots, &count))
        return payload_api_error("internal_error", "Failed to read installed payloads", out, size);

    /* Each source is refreshed and searched once, however many copies use it. */
    SourceAnswer *answers = calloc(count ? count : 1, sizeof(*answers));
    if (!answers) { slot_free_all(slots); return payload_api_error("internal_error", "Out of memory", out, size); }
    size_t answer_count = 0;

    JsonListBuilder jb = { out, size, 0, 1, 0 };
    char id_e[6 * 128];
    json_escape_checked(&jb, id, id_e, sizeof(id_e));
    json_append(&jb, "{\"ok\":true,\"id\":\"%s\",\"installed\":", id_e);
    size_t listed = 0;
    for (size_t pass = 0; pass < 2; pass++) {
        if (pass) json_append(&jb, "%s,\"slots\":[", listed ? "true" : "false");
        size_t written = 0;
        for (size_t i = 0; i < count; i++) {
            SlotMeta *m = &slots[i];
            int repo = is_repo(m);
            if (!(repo ? !strcmp(m->id, id) : local_matches(m, id))) continue;
            if (!pass) { listed++; continue; }

            char key_e[6 * 128], ver_e[6 * 64], name_e[6 * 256], url_e[6 * 1024];
            json_escape_checked(&jb, m->slot_key, key_e, sizeof(key_e));
            json_escape_checked(&jb, repo ? m->version : "", ver_e, sizeof(ver_e));
            json_append(&jb, "%s{\"slot\":\"%s\",\"kind\":\"%s\",\"installed_version\":\"%s\"",
                        written++ ? "," : "", key_e, repo ? "repo" : "local", ver_e);
            if (!repo) {
                json_append(&jb, ",\"update_available\":false,\"updatable\":false,\"reason\":\"local_slot\"}");
                continue;
            }

            SourceAnswer *a = NULL;
            for (size_t k = 0; k < answer_count && !a; k++)
                if (!strcmp(answers[k].url, m->source_url)) a = &answers[k];
            if (!a) {
                /* Keyed by the slot's own URL; the configured URL may differ (old official URL). */
                a = &answers[answer_count++];
                snprintf(a->url, sizeof(a->url), "%s", m->source_url);
                char url[1024], name[256];
                int found = sources_find_configured(m->source_url, url, sizeof(url), name, sizeof(name));
                a->configured = found == 0 ? 1 : (found == -1 ? 0 : -1);
                if (a->configured == 1) {
                    snprintf(a->name, sizeof(a->name), "%s", name);
                    a->lookup = sources_catalog_lookup(url, id, force, &a->result);
                }
            }
            json_escape_checked(&jb, a->configured == 1 ? a->name : m->source_name, name_e, sizeof(name_e));
            json_escape_checked(&jb, m->source_url, url_e, sizeof(url_e));
            json_append(&jb, ",\"source_name\":\"%s\",\"source_url\":\"%s\"", name_e, url_e);

            if (a->configured != 1) {
                json_append(&jb, ",\"update_available\":false,\"updatable\":false,\"reason\":\"%s\"}",
                            a->configured == 0 ? "source_removed" : "internal_error");
                continue;
            }
            char checked[32];
            format_time(a->result.checked_at, checked);
            const char *reason = NULL;
            int available = 0;
            if (a->lookup == SOURCES_LOOKUP_FOUND) {
                const RepoPayload *e = &a->result.entry;
                char latest_e[6 * 64];
                json_escape_checked(&jb, e->version, latest_e, sizeof(latest_e));
                json_append(&jb, ",\"latest_version\":\"%s\"", latest_e);
                available = update_rules_status(e->version, e->last_update, e->checksum,
                                                m->version, m->last_update, m->checksum) == UPDATE_RULES_UPDATE;
            } else if (a->lookup == SOURCES_LOOKUP_MISSING) {
                reason = "not_in_catalog";
            }
            json_append(&jb, ",\"update_available\":%s,\"updatable\":%s",
                        available ? "true" : "false", reason ? "false" : "true");
            if (reason) json_append(&jb, ",\"reason\":\"%s\"", reason);
            if (checked[0]) json_append(&jb, ",\"catalog_checked_at\":\"%s\"", checked);
            json_append(&jb, ",\"stale\":%s}",
                        a->result.stale || a->lookup == SOURCES_LOOKUP_UNAVAILABLE ? "true" : "false");
        }
    }
    json_append(&jb, "]}");
    free(answers);
    slot_free_all(slots);
    return jb.error ? serialization_error(out, size) : 200;
}

/* ── update ───────────────────────────────────────────────── */

int payload_api_update(const char *id, const char *slot, char *out, size_t size) {
    int status = check_target(id, slot, out, size);
    if (status) return status;
    SlotMeta m;
    if ((status = resolve(id, slot, 1, &m, out, size))) return status;

    char url[1024], source_name[256];
    int configured = sources_find_configured(m.source_url, url, sizeof(url), source_name, sizeof(source_name));
    if (configured == -1)
        return payload_api_error("source_removed", "This copy's source is no longer configured", out, size);
    if (configured)
        return payload_api_error("internal_error", "Failed to read payload sources", out, size);

    SourcesCatalogLookup lookup;
    int found = sources_catalog_lookup(url, m.id, 0, &lookup);
    if (found == SOURCES_LOOKUP_UNAVAILABLE)
        return payload_api_error("download_failed", "The catalog couldn't be downloaded", out, size);
    if (found == SOURCES_LOOKUP_MISSING)
        return payload_api_error("not_in_catalog", "The source no longer lists this id", out, size);
    const RepoPayload *e = &lookup.entry;

    char key_e[6 * 128], ver_e[6 * 64], new_e[6 * 64];
    JsonListBuilder jb = { out, size, 0, 1, 0 };
    if (update_rules_status(e->version, e->last_update, e->checksum,
                            m.version, m.last_update, m.checksum) != UPDATE_RULES_UPDATE) {
        json_escape_checked(&jb, m.slot_key, key_e, sizeof(key_e));
        json_escape_checked(&jb, m.version, ver_e, sizeof(ver_e));
        json_append(&jb, "{\"ok\":true,\"updated\":false,\"slot\":\"%s\",\"version\":\"%s\"}", key_e, ver_e);
        return jb.error ? serialization_error(out, size) : 200;
    }

    /* Same slot normally; a copy from the old official URL moves to the
     * current official slot, carrying its autoload and favorites entries. */
    char expected[128];
    if (slot_repo_key(m.id, url, expected, sizeof(expected)))
        return payload_api_error("internal_error", "Invalid slot", out, size);
    const char *replace = strcmp(expected, m.slot_key) ? m.slot_key : NULL;

    char *install = malloc(SMALL_INSTALL_RESPONSE);
    if (!install) return payload_api_error("internal_error", "Out of memory", out, size);
    int failure = 0;
    int rc = sources_repo_install_nowait(url, m.id, "replace", replace, install, SMALL_INSTALL_RESPONSE, &failure);
    char new_slot[128] = "";
    if (!rc && json_extract_string(install, install + strlen(install), "slot", new_slot, sizeof(new_slot)))
        new_slot[0] = '\0';
    free(install);
    if (rc) {
        pldmgr_log("[API] Update of %s failed (%d)\n", m.slot_key, failure);
        if (failure == SOURCES_INSTALL_BUSY)
            return payload_api_error("busy", "Another install or update is in progress", out, size);
        if (failure == SOURCES_INSTALL_DOWNLOAD_FAILED)
            return payload_api_error("download_failed", "Download or checksum verification failed; nothing was changed", out, size);
        if (failure == SOURCES_INSTALL_NOT_IN_CATALOG)
            return payload_api_error("not_in_catalog", "The source no longer lists this id", out, size);
        return payload_api_error("internal_error", "The update could not be stored", out, size);
    }

    const char *display = e->name[0] ? e->name : m.id;
    pldmgr_log("[API] Updated %s from %s to %s\n", new_slot[0] ? new_slot : m.slot_key, m.version, e->version);
    pldmgr_notify("%s updated to %s", display, e->version);

    json_escape_checked(&jb, new_slot[0] ? new_slot : m.slot_key, key_e, sizeof(key_e));
    json_escape_checked(&jb, m.version, ver_e, sizeof(ver_e));
    json_escape_checked(&jb, e->version, new_e, sizeof(new_e));
    json_append(&jb, "{\"ok\":true,\"updated\":true,\"slot\":\"%s\",\"previous_version\":\"%s\",\"version\":\"%s\"}",
                key_e, ver_e, new_e);
    return jb.error ? serialization_error(out, size) : 200;
}

/* ── launch ───────────────────────────────────────────────── */

int payload_api_launch(const char *id, const char *slot, char *out, size_t size) {
    int status = check_target(id, slot, out, size);
    if (status) return status;
    SlotMeta m;
    if ((status = resolve(id, slot, 0, &m, out, size))) return status;

    char path[512];
    if (slot_resolve(m.slot_key, path, sizeof(path)) || is_pldmgr_name(path))
        return payload_api_error("launch_failed", "The stored payload file is missing or invalid", out, size);
    if (ps5_launch_elf(path)) {
        pldmgr_log("[API] Launch of %s failed\n", m.slot_key);
        return payload_api_error("launch_failed", "The payload couldn't be started", out, size);
    }
    pldmgr_log("[API] Launched %s\n", m.slot_key);

    char key_e[6 * 128], ver_e[6 * 64];
    JsonListBuilder jb = { out, size, 0, 1, 0 };
    json_escape_checked(&jb, m.slot_key, key_e, sizeof(key_e));
    json_escape_checked(&jb, is_repo(&m) ? m.version : "", ver_e, sizeof(ver_e));
    json_append(&jb, "{\"ok\":true,\"slot\":\"%s\",\"version\":\"%s\"}", key_e, ver_e);
    return jb.error ? serialization_error(out, size) : 200;
}
