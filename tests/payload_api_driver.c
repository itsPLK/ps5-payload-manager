/* The payload API (src/payload_api.c) against real slot storage, sources,
 * catalog caching and the real install pipeline. Only the network, the ELF
 * loader and notifications are replaced. Run by tests/run_payload_api_tests.py
 * inside a temporary storage directory. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "config.h"
#include "json_helpers.h"
#include "payload_api.h"
#include "pldmgr.h"
#include "sha256.h"
#include "slot.h"
#include "sources.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d: %s\n  last response: %s\n", \
    __FILE__, __LINE__, #x, out); exit(1); } } while (0)

static char out[PAYLOAD_API_RESPONSE_SIZE];
static int checks;
#define EXPECT(call, status) do { int _s = (call); checks++; CHECK(_s == (status)); } while (0)

/* ── Replaced services ────────────────────────────────────── */

void pldmgr_log(const char *fmt, ...) { (void)fmt; }
void pldmgr_autoload_abort(void) {}
int pldmgr_autoload_update_config_entry(const char *a, const char *b) {
    return config_update_list_entry(AUTOLOAD_CONFIG_PATH, a, b);
}
static char notified[512];
void pldmgr_notify(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(notified, sizeof(notified), fmt, ap); va_end(ap);
}
static char launched[512];
static int launch_result;
int ps5_launch_elf(const char *path) { snprintf(launched, sizeof(launched), "%s", path); return launch_result; }

/* A tiny in-memory network: URL -> body, or failure. */
#define MAX_URLS 16
static struct { char url[256]; char body[8192]; int fail; int hits; } net[MAX_URLS];
static void (*during_payload_download)(void);
static int find_url(const char *url) {
    for (int i = 0; i < MAX_URLS; i++) if (!strcmp(net[i].url, url)) return i;
    return -1;
}
static void serve(const char *url, const char *body, int fail) {
    int i = find_url(url);
    for (int k = 0; i < 0 && k < MAX_URLS; k++) if (!net[k].url[0]) i = k;
    snprintf(net[i].url, sizeof(net[i].url), "%s", url);
    snprintf(net[i].body, sizeof(net[i].body), "%s", body);
    net[i].fail = fail;
}
static int hits(const char *url) { int i = find_url(url); return i < 0 ? 0 : net[i].hits; }
static int fetch(const char *url, const char *path) {
    int i = find_url(url);
    if (i < 0) return -1;
    net[i].hits++;
    if (strstr(url, "files.test") && during_payload_download) during_payload_download();
    if (net[i].fail) return -1;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    size_t n = strlen(net[i].body);
    int ok = fwrite(net[i].body, 1, n, f) == n;
    return fclose(f) || !ok ? -1 : 0;
}
int download_to_file(const char *url, const char *path) { return fetch(url, path); }
int download_to_file_limited(const char *url, const char *path, size_t limit) { (void)limit; return fetch(url, path); }

/* ── Fixtures ─────────────────────────────────────────────── */

#define CUSTOM_URL "http://custom.test/repo.json"

static void sha_hex(const char *text, char hex[65]) {
    SHA256_CTX ctx; unsigned char digest[32];
    sha256_init(&ctx); sha256_update(&ctx, (const unsigned char *)text, strlen(text)); sha256_final(&ctx, digest);
    for (int i = 0; i < 32; i++) sprintf(hex + 2 * i, "%02x", digest[i]);
}

/* Catalog with one "demo" entry (or none when version is NULL) plus "other". */
static void catalog(const char *source_url, const char *version, const char *bytes, int bad_checksum) {
    char payload_url[256], entry[2048] = "", checksum[65], other_sum[65];
    if (version) {
        snprintf(payload_url, sizeof(payload_url), "http://files.test/demo-%s-%08x.elf", version, (unsigned)strlen(source_url));
        serve(payload_url, bytes, 0);
        sha_hex(bad_checksum ? "something else" : bytes, checksum);
        snprintf(entry, sizeof(entry),
                 "{\"id\":\"demo\",\"name\":\"Demo\",\"filename\":\"demo_%s.elf\",\"url\":\"%s\","
                 "\"version\":\"%s\",\"last_update\":\"2026-11-29\",\"checksum\":\"%s\"},",
                 version, payload_url, version, checksum);
    }
    serve("http://files.test/other.elf", "other bytes", 0);
    sha_hex("other bytes", other_sum);
    char json[8192];
    snprintf(json, sizeof(json), "{\"name\":\"Fixture\",\"payloads\":[%s"
             "{\"id\":\"other\",\"name\":\"Other\",\"filename\":\"other.elf\",\"url\":\"http://files.test/other.elf\","
             "\"version\":\"1.0\",\"checksum\":\"%s\"}]}", entry, other_sum);
    serve(source_url, json, 0);
}

/* Make the cached copy of a catalog look `age` seconds old. */
static void age_cache(const char *source_url, long age) {
    char hash[16], path[512];
    slot_source_hash(source_url, hash, sizeof(hash));
    snprintf(path, sizeof(path), "%s/repo_cache_%s.json.ts", BASE_DATA_DIR, hash);
    FILE *f = fopen(path, "w");
    if (!f) { fprintf(stderr, "no cache timestamp %s\n", path); exit(1); }
    fprintf(f, "%ld", (long)time(NULL) - age);
    fclose(f);
}

static void write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "w");
    if (!f || fputs(text, f) < 0 || fclose(f)) { fprintf(stderr, "write %s\n", path); exit(1); }
}

static void configure_sources(int with_custom) {
    write_text(SOURCES_CONFIG_PATH, with_custom
        ? "{\"sources\":[{\"id\":\"custom\",\"name\":\"Custom\",\"url\":\"" CUSTOM_URL "\"}]}"
        : "{\"sources\":[]}");
}

static void install(const char *source_url, const char *id, const char *mode) {
    char json[4096];
    if (sources_repo_install(source_url, id, mode, NULL, json, sizeof(json)) || !strstr(json, "\"ok\":true")) {
        fprintf(stderr, "install %s from %s failed: %s\n", id, source_url, json); exit(1);
    }
}

static void installed_bytes(const char *key, const char *expected) {
    char path[512], buf[256] = "";
    CHECK(!slot_resolve(key, path, sizeof(path)));
    FILE *f = fopen(path, "rb"); CHECK(f);
    size_t n = fread(buf, 1, sizeof(buf) - 1, f); fclose(f); buf[n] = 0;
    CHECK(!strcmp(buf, expected));
}

/* First "key":"value" anywhere in the response, nested objects included. */
static void field(const char *key, char *value, size_t size) {
    char pattern[64]; snprintf(pattern, sizeof(pattern), "\"%s\":\"", key);
    const char *start = strstr(out, pattern), *end;
    value[0] = 0;
    if (!start) return;
    start += strlen(pattern);
    end = strchr(start, '"');
    if (end && (size_t)(end - start) < size) { memcpy(value, start, (size_t)(end - start)); value[end - start] = 0; }
}
static int has(const char *text) { return strstr(out, text) != NULL; }

static char official_key[128], custom_key[128];

/* ── Scenarios ────────────────────────────────────────────── */

static void reentrant_update(void) {
    during_payload_download = NULL;
    /* The install lock is held by the update that is downloading right now. */
    EXPECT(payload_api_update("demo", NULL, out, sizeof(out)), 409);
    CHECK(has("\"error\":\"busy\""));
}

/* Real version list, download verification and slot replacement with fixture bytes. */
static void version_selection(void) {
    memset(net, 0, sizeof(net));

    char digest[65];
    char manifest[4096];
    char key[128];
    char path[512];

    sha_hex("clock one", digest);

    const char *first = "https://files.test/clock-1.elf";
    const char *latest = "https://files.test/clock-3.elf";

    serve(first, "clock one", 0);
    serve(latest, "clock three", 0);
    serve("https://files.test/clock-2.elf", "clock two", 0);

    snprintf(manifest, sizeof(manifest),
        "{\"payloads\":[{\"name\":\"Clock\",\"id\":\"clock\",\"version\":\"v3\","
        "\"url\":\"%s\",\"filename\":\"clock-3.elf\",\"versions\":["
        "{\"version\":\"v1\",\"url\":\"%s\",\"filename\":\"clock-1.elf\","
        "\"checksum\":\"%s\",\"last_update\":\"2026-01-02\"},"
        "{\"version\":\"v2+build\",\"url\":\"https://files.test/clock-2.elf\","
        "\"filename\":\"clock-2.elf\"},"
        "{\"version\":\"v1\",\"url\":\"https://files.test/duplicate\","
        "\"filename\":\"duplicate.elf\"},"
        "{\"version\":\"v3\",\"url\":\"https://files.test/shadow\",\"filename\":\"shadow.elf\"},"
        "{\"version\":\"bad\",\"url\":\"https://files.test/x\",\"filename\":\"../x.elf\"},"
        "{\"version\":\"bad-hash\",\"url\":\"https://files.test/x\","
        "\"filename\":\"x.elf\",\"checksum\":\"abc\"}]}]}",
        latest, first, digest);

    serve(REPOSITORY_SOURCE_URL, manifest, 0);
    CHECK(!sources_clear_cache());
    CHECK(!slot_repo_key("clock", REPOSITORY_SOURCE_URL, key, sizeof(key)));

    CHECK(sources_versions_json("default", "clock", out, sizeof(out)));
    CHECK(has("\"ok\":true") &&
          has("\"version\":\"v1\"") &&
          has("\"version\":\"v2+build\""));
    CHECK(!has("v3") &&
          !has("duplicate") &&
          !has("bad") &&
          !has("https://"));
    CHECK(!sources_versions_json(NULL, "clock", out, 8) && !out[0]);
    CHECK(sources_versions_json("https://unknown.test", "clock", out, sizeof(out)) &&
          has("\"ok\":false"));

    install(NULL, "clock", NULL);
    installed_bytes(key, "clock three");

    CHECK(!sources_repo_install_version("default", "clock", "v1", NULL, NULL, out, sizeof(out)));
    installed_bytes(key, "clock one");
    CHECK(has("\"version\":\"v1\"") &&
          has("clock-1.elf"));
    CHECK(!slot_resolve(key, path, sizeof(path)));

    char *slash = strrchr(path, '/');
    CHECK(slash);
    *slash = 0;

    SlotMeta meta;
    CHECK(!slot_read_meta(path, &meta));
    CHECK(!strcmp(meta.version, "v1") &&
          !strcmp(meta.url, first) &&
          !strcmp(meta.checksum, digest));
    CHECK(!strcmp(meta.last_update, "2026-01-02") && !strcmp(meta.id, "clock"));

    CHECK(!sources_repo_install_version(NULL, "clock", "v2+build", NULL, NULL, out, sizeof(out)));
    installed_bytes(key, "clock two");

    /* Unknown, empty, invalid, or corrupt releases never fall back to latest,
     * even if the catalog is refreshed during an integrity retry. */
    CHECK(sources_repo_install_version(NULL, "clock", "", NULL, NULL, out, sizeof(out)));
    CHECK(sources_repo_install_version(NULL, "clock", "bad-hash", NULL, NULL, out, sizeof(out)));
    CHECK(sources_repo_install_version(NULL, "clock", "v99", NULL, NULL, out, sizeof(out)));
    CHECK(sources_repo_install_version(NULL, "pldmgr", "v1", NULL, NULL, out, sizeof(out)));

    /* The selected release vanishes between list and install. */
    CHECK(sources_versions_json(NULL, "clock", out, sizeof(out)) &&
          has("\"version\":\"v1\""));

    serve(REPOSITORY_SOURCE_URL,
          "[{\"id\":\"clock\",\"name\":\"Clock\",\"filename\":\"clock-3.elf\","
          "\"version\":\"v3\",\"url\":\"https://files.test/clock-3.elf\",\"versions\":[]}]", 0);
    CHECK(!sources_ensure_fresh(REPOSITORY_SOURCE_URL, 1));

    CHECK(sources_repo_install_version(NULL, "clock", "v1", NULL, NULL, out, sizeof(out)));
    CHECK(hits(first) == 1 && hits(latest) == 1);
    installed_bytes(key, "clock two");

    serve(REPOSITORY_SOURCE_URL, manifest, 0);
    CHECK(!sources_ensure_fresh(REPOSITORY_SOURCE_URL, 1));

    serve(first, "wrong bytes", 0);

    CHECK(sources_repo_install_version(NULL, "clock", "v1", NULL, NULL, out, sizeof(out)));
    CHECK(hits(latest) == 1 && hits(first) == 3);
    installed_bytes(key, "clock two");

    install(NULL, "clock", NULL);
    installed_bytes(key, "clock three");

    /* Upstream discovery must select the same build variant and digest. */
    const char *releases_url = "https://api.github.com/repos/example/clock/releases?per_page=50";
    const char *asset_url = "https://github.com/example/clock/releases/download/v1/clock-1.elf";

    serve(REPOSITORY_SOURCE_URL,
          "[{\"id\":\"clock\",\"name\":\"Clock\",\"filename\":\"clock.elf\","
          "\"version\":\"v3\",\"url\":\"https://files.test/clock-3.elf\","
          "\"source_direct\":\"https://github.com/example/clock/releases/download/v3/clock-3.elf\"}]", 0);
    CHECK(!sources_ensure_fresh(REPOSITORY_SOURCE_URL, 1));

    char releases[2048];

    snprintf(releases, sizeof(releases),
        "[{\"tag_name\":\"v1\",\"draft\":false,\"published_at\":\"2026-01-02T02:00:00Z\","
        "\"assets\":[{\"name\":\"clock-1.elf\",\"digest\":\"sha256:%s\","
        "\"browser_download_url\":\"%s\"}]},"
        "{\"tag_name\":\"v2\",\"assets\":[{\"name\":\"clock-2.elf\",\"digest\":null}]},"
        "{\"tag_name\":\"v0\",\"assets\":[{\"name\":\"clock-0-extra.elf\","
        "\"digest\":\"sha256:%s\","
        "\"browser_download_url\":\"https://github.com/example/clock/releases/download/v0/clock-0-extra.elf\"}]}]",
        digest, asset_url, digest);

    serve(releases_url, releases, 0);
    serve(asset_url, "clock one", 0);

    CHECK(sources_versions_json(NULL, "clock", out, sizeof(out)));
    CHECK(has("\"version\":\"v1\"") &&
          has("2026-01-02") &&
          !has("v2") &&
          !has("v0"));
    CHECK(!sources_repo_install_version(NULL, "clock", "v1", NULL, NULL, out, sizeof(out)));
    CHECK(hits(releases_url) == 1 && hits(asset_url) == 1);
    installed_bytes(key, "clock one");

    CHECK(!sources_clear_cache());
}

int main(void) {
    char value[256];
    slot_repo_key("demo", REPOSITORY_SOURCE_URL, official_key, sizeof(official_key));
    slot_repo_key("demo", CUSTOM_URL, custom_key, sizeof(custom_key));
    CHECK(!ensure_dir_recursive(PAYLOADS_STORAGE_DIR));
    configure_sources(1);

    /* info */
    EXPECT(payload_api_info(1, out, sizeof(out)), 200);
    CHECK(!strcmp(out, "{\"ok\":true,\"version\":\"" MENU_VERSION "\",\"api\":1,\"enabled\":true}"));
    EXPECT(payload_api_info(0, out, sizeof(out)), 200);
    CHECK(has("\"enabled\":false"));

    /* Parameters */
    EXPECT(payload_api_status(NULL, NULL, out, sizeof(out)), 400); CHECK(has("\"error\":\"bad_request\""));
    EXPECT(payload_api_status("", NULL, out, sizeof(out)), 400);
    EXPECT(payload_api_status("PrefBar", NULL, out, sizeof(out)), 400); CHECK(has("prefbar"));
    EXPECT(payload_api_status("demo", "2", out, sizeof(out)), 400);
    EXPECT(payload_api_status("pldmgr", NULL, out, sizeof(out)), 409); CHECK(has("\"error\":\"not_allowed\""));
    EXPECT(payload_api_update(NULL, NULL, out, sizeof(out)), 400);
    EXPECT(payload_api_update("demo", "repo/demo@x", out, sizeof(out)), 400);
    EXPECT(payload_api_launch("pldmgr", NULL, out, sizeof(out)), 409);
    EXPECT(payload_api_update("PLDMGR", NULL, out, sizeof(out)), 400);

    /* Nothing installed */
    catalog(REPOSITORY_SOURCE_URL, "v1.0.0", "demo 1.0.0", 0);
    EXPECT(payload_api_status("demo", NULL, out, sizeof(out)), 200);
    CHECK(!strcmp(out, "{\"ok\":true,\"id\":\"demo\",\"installed\":false,\"slots\":[]}"));
    EXPECT(payload_api_update("demo", NULL, out, sizeof(out)), 404); CHECK(has("not_installed"));
    EXPECT(payload_api_launch("demo", NULL, out, sizeof(out)), 404);
    EXPECT(payload_api_update(NULL, "repo/demo@00000000", out, sizeof(out)), 404);

    /* Installed and current */
    install(REPOSITORY_SOURCE_URL, "demo", NULL);
    int official_hits = hits(REPOSITORY_SOURCE_URL);
    EXPECT(payload_api_status("demo", NULL, out, sizeof(out)), 200);
    CHECK(has("\"installed\":true")); CHECK(has("\"kind\":\"repo\""));
    CHECK(has("\"installed_version\":\"v1.0.0\"")); CHECK(has("\"latest_version\":\"v1.0.0\""));
    CHECK(has("\"update_available\":false,\"updatable\":true"));
    CHECK(has("\"source_name\":\"Official Repository\"")); CHECK(has("\"stale\":false"));
    field("catalog_checked_at", value, sizeof(value)); CHECK(strlen(value) == 20 && value[19] == 'Z');
    field("slot", value, sizeof(value)); CHECK(!strcmp(value, official_key));
    EXPECT(payload_api_update("demo", NULL, out, sizeof(out)), 200);
    CHECK(has("\"updated\":false")); CHECK(has("\"version\":\"v1.0.0\""));

    /* A new release: invisible until the cache is due, refresh=1 is rate-limited */
    catalog(REPOSITORY_SOURCE_URL, "v1.0.1", "demo 1.0.1", 0);
    EXPECT(payload_api_status("demo", NULL, out, sizeof(out)), 200);
    CHECK(has("\"update_available\":false")); CHECK(hits(REPOSITORY_SOURCE_URL) == official_hits);
    EXPECT(payload_api_status("demo", "1", out, sizeof(out)), 200);
    CHECK(has("\"update_available\":false")); CHECK(hits(REPOSITORY_SOURCE_URL) == official_hits);
    age_cache(REPOSITORY_SOURCE_URL, SOURCES_FORCED_REFRESH_MIN_SECONDS + 5);
    EXPECT(payload_api_status("demo", "1", out, sizeof(out)), 200);
    CHECK(hits(REPOSITORY_SOURCE_URL) == official_hits + 1);
    CHECK(has("\"latest_version\":\"v1.0.1\"")); CHECK(has("\"update_available\":true,\"updatable\":true"));
    /* The normal 3 hour rule refreshes without refresh=1 */
    catalog(REPOSITORY_SOURCE_URL, "v1.0.2", "demo 1.0.2", 0);
    age_cache(REPOSITORY_SOURCE_URL, REPOSITORY_REFRESH_INTERVAL_SEC + 5);
    EXPECT(payload_api_status("demo", NULL, out, sizeof(out)), 200);
    CHECK(has("\"latest_version\":\"v1.0.2\""));

    /* Update, then nothing more to do */
    write_text(AUTOLOAD_CONFIG_PATH, "");
    char autoload_line[160]; snprintf(autoload_line, sizeof(autoload_line), "%s\n", official_key);
    write_text(AUTOLOAD_CONFIG_PATH, autoload_line);
    notified[0] = 0;
    EXPECT(payload_api_update("demo", NULL, out, sizeof(out)), 200);
    CHECK(has("\"updated\":true")); CHECK(has("\"previous_version\":\"v1.0.0\"")); CHECK(has("\"version\":\"v1.0.2\""));
    field("slot", value, sizeof(value)); CHECK(!strcmp(value, official_key));
    CHECK(!strcmp(notified, "Demo updated to v1.0.2"));
    installed_bytes(official_key, "demo 1.0.2");
    EXPECT(payload_api_update("demo", NULL, out, sizeof(out)), 200); CHECK(has("\"updated\":false"));

    /* A bad download changes nothing */
    catalog(REPOSITORY_SOURCE_URL, "v1.0.3", "demo 1.0.3", 1);
    age_cache(REPOSITORY_SOURCE_URL, REPOSITORY_REFRESH_INTERVAL_SEC + 5);
    EXPECT(payload_api_update("demo", NULL, out, sizeof(out)), 502); CHECK(has("download_failed"));
    installed_bytes(official_key, "demo 1.0.2");

    /* Busy while another install holds the lock */
    catalog(REPOSITORY_SOURCE_URL, "v1.0.4", "demo 1.0.4", 0);
    age_cache(REPOSITORY_SOURCE_URL, REPOSITORY_REFRESH_INTERVAL_SEC + 5);
    during_payload_download = reentrant_update;
    EXPECT(payload_api_update("demo", NULL, out, sizeof(out)), 200);
    CHECK(has("\"version\":\"v1.0.4\""));

    /* Offline: the old cache is used and reported as stale */
    serve(REPOSITORY_SOURCE_URL, "", 1);
    age_cache(REPOSITORY_SOURCE_URL, REPOSITORY_REFRESH_INTERVAL_SEC + 5);
    EXPECT(payload_api_status("demo", NULL, out, sizeof(out)), 200);
    CHECK(has("\"latest_version\":\"v1.0.4\"")); CHECK(has("\"stale\":true"));

    /* Removed from the catalog */
    catalog(REPOSITORY_SOURCE_URL, NULL, NULL, 0);
    age_cache(REPOSITORY_SOURCE_URL, REPOSITORY_REFRESH_INTERVAL_SEC + 5);
    EXPECT(payload_api_status("demo", NULL, out, sizeof(out)), 200);
    CHECK(has("\"updatable\":false,\"reason\":\"not_in_catalog\""));
    EXPECT(payload_api_update("demo", NULL, out, sizeof(out)), 404); CHECK(has("not_in_catalog"));
    catalog(REPOSITORY_SOURCE_URL, "v1.0.4", "demo 1.0.4", 0);
    age_cache(REPOSITORY_SOURCE_URL, REPOSITORY_REFRESH_INTERVAL_SEC + 5);

    /* Launch */
    launched[0] = 0; launch_result = 0;
    EXPECT(payload_api_launch("demo", NULL, out, sizeof(out)), 200);
    CHECK(strstr(launched, "/payloads/repo/demo@") && strstr(launched, "demo_v1.0.4.elf"));
    CHECK(has("\"version\":\"v1.0.4\""));
    launch_result = -1;
    EXPECT(payload_api_launch(NULL, official_key, out, sizeof(out)), 500); CHECK(has("launch_failed"));
    launch_result = 0;

    /* Same id from a second source: both listed, id is ambiguous, slot= works */
    catalog(CUSTOM_URL, "v2.0.0", "custom demo 2.0.0", 0);
    install(CUSTOM_URL, "demo", "keep_both");
    EXPECT(payload_api_status("demo", NULL, out, sizeof(out)), 200);
    CHECK(has(official_key) && has(custom_key)); CHECK(has("\"source_name\":\"Custom\""));
    EXPECT(payload_api_update("demo", NULL, out, sizeof(out)), 409); CHECK(has("ambiguous_slot"));
    EXPECT(payload_api_launch("demo", NULL, out, sizeof(out)), 409);
    catalog(CUSTOM_URL, "v2.0.1", "custom demo 2.0.1", 0);
    age_cache(CUSTOM_URL, REPOSITORY_REFRESH_INTERVAL_SEC + 5);
    EXPECT(payload_api_update(NULL, custom_key, out, sizeof(out)), 200); CHECK(has("\"version\":\"v2.0.1\""));
    installed_bytes(custom_key, "custom demo 2.0.1");
    installed_bytes(official_key, "demo 1.0.4");

    /* The source was removed from settings */
    configure_sources(0);
    EXPECT(payload_api_status("demo", NULL, out, sizeof(out)), 200);
    CHECK(has("\"updatable\":false,\"reason\":\"source_removed\""));
    EXPECT(payload_api_update(NULL, custom_key, out, sizeof(out)), 409); CHECK(has("source_removed"));
    EXPECT(payload_api_launch(NULL, custom_key, out, sizeof(out)), 200);  /* still installed */
    CHECK(!slot_delete(custom_key));
    configure_sources(1);

    /* Uploaded / USB copies: listed as a guess, never updated, launchable by slot */
    SlotMeta meta = {0}; char key[128];
    meta.schema = PAYLOAD_SLOT_SCHEMA; strcpy(meta.kind, SLOT_KIND_LOCAL);
    strcpy(meta.filename, "demo_v1.0.elf"); strcpy(meta.origin, "usb");
    char input[512]; snprintf(input, sizeof(input), "%s/input", PAYLOADS_STORAGE_DIR);
    write_text(input, "local demo");
    CHECK(!slot_commit_file("local/demo", input, "new", &meta, 0, key, sizeof(key)));
    strcpy(meta.filename, "lonely-ps5.elf");
    write_text(input, "lonely");
    char lonely[128];
    CHECK(!slot_commit_file("local/lonely", input, "new", &meta, 0, lonely, sizeof(lonely)));
    EXPECT(payload_api_status("demo", NULL, out, sizeof(out)), 200);
    CHECK(has("\"slot\":\"local/demo\",\"kind\":\"local\",\"installed_version\":\"\",\"update_available\":false,\"updatable\":false,\"reason\":\"local_slot\""));
    EXPECT(payload_api_update("demo", NULL, out, sizeof(out)), 200);   /* id means the catalog copy */
    EXPECT(payload_api_update(NULL, "local/demo", out, sizeof(out)), 409); CHECK(has("local_slot"));
    EXPECT(payload_api_status("lonely", NULL, out, sizeof(out)), 200); CHECK(has("\"installed\":true"));
    EXPECT(payload_api_update("lonely", NULL, out, sizeof(out)), 409); CHECK(has("local_slot"));
    EXPECT(payload_api_launch("lonely", NULL, out, sizeof(out)), 404); CHECK(has("not_installed"));
    EXPECT(payload_api_launch(NULL, lonely, out, sizeof(out)), 200);
    CHECK(strstr(launched, "lonely-ps5.elf")); CHECK(has("\"version\":\"\""));

    /* A copy from the old official URL moves to the current official slot */
    CHECK(!slot_delete(official_key));
    char legacy_key[128];
    slot_repo_key("demo", LEGACY_REPOSITORY_SOURCE_URL, legacy_key, sizeof(legacy_key));
    memset(&meta, 0, sizeof(meta));
    meta.schema = PAYLOAD_SLOT_SCHEMA; strcpy(meta.kind, SLOT_KIND_REPO); strcpy(meta.id, "demo");
    strcpy(meta.filename, "demo_v0.9.elf"); strcpy(meta.version, "v0.9");
    strcpy(meta.source_url, LEGACY_REPOSITORY_SOURCE_URL);
    write_text(input, "legacy demo");
    CHECK(!slot_commit_file(legacy_key, input, "new", &meta, 0, key, sizeof(key)));
    snprintf(autoload_line, sizeof(autoload_line), "%s\n", legacy_key);
    write_text(AUTOLOAD_CONFIG_PATH, autoload_line);
    EXPECT(payload_api_status("demo", NULL, out, sizeof(out)), 200);
    CHECK(has("\"update_available\":true")); CHECK(has("\"source_name\":\"Official Repository\""));
    EXPECT(payload_api_update("demo", NULL, out, sizeof(out)), 200);
    field("slot", value, sizeof(value)); CHECK(!strcmp(value, official_key));
    installed_bytes(official_key, "demo 1.0.4");
    char path[512]; CHECK(slot_resolve(legacy_key, path, sizeof(path)));   /* old slot is gone */
    FILE *f = fopen(AUTOLOAD_CONFIG_PATH, "r"); CHECK(f);
    char line[256] = ""; CHECK(fgets(line, sizeof(line), f)); fclose(f);
    CHECK(!strncmp(line, official_key, strlen(official_key)));

    /* Payload Manager's own slot is off limits even by slot key */
    memset(&meta, 0, sizeof(meta));
    meta.schema = PAYLOAD_SLOT_SCHEMA; strcpy(meta.kind, SLOT_KIND_LOCAL); strcpy(meta.filename, "pldmgr.elf");
    write_text(input, "manager");
    if (!slot_commit_file("local/pldmgr", input, "new", &meta, 0, key, sizeof(key))) {
        EXPECT(payload_api_launch(NULL, key, out, sizeof(out)), 409); CHECK(has("not_allowed"));
    }

    version_selection();
    printf("Payload API: %d backend checks passed\n", checks);
    return 0;
}
