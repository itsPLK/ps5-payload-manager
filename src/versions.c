#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "versions.h"
#include "json_helpers.h"
#include "slot.h"

typedef struct {
    const RepoPayload *entry;
    RepoVersion *versions;
    size_t count;
} VersionList;

static void add_version(VersionList *list, const RepoVersion *release) {
    if (list->count >= MAX_REPO_VERSIONS ||
        !release->version[0] ||
        !strcmp(list->entry->version, release->version) ||
        (strncasecmp(release->url, "https://", 8) &&
         strncasecmp(release->url, "http://", 7))) {
        return;
    }

    const char *host = strstr(release->url, "://") + 3;
    if (!*host || *host == '/' ||
        strpbrk(release->url, " \r\n\t") ||
        strchr(release->filename, '\\')) {
        return;
    }

    for (const unsigned char *character = (const unsigned char *)release->version;
         *character; character++) {
        if (iscntrl(*character)) {
            return;
        }
    }

    for (size_t index = 0; index < list->count; index++) {
        if (!strcmp(list->versions[index].version, release->version)) {
            return;
        }
    }

    RepoPayload candidate = *list->entry;
    strcpy(candidate.filename, release->filename);
    strcpy(candidate.checksum, release->checksum);
    if (repository_entry_valid(&candidate)) {
        list->versions[list->count++] = *release;
    }
}

/* Read a direct array member, irrespective of field order. */
typedef struct {
    const char *key;
    const char *start;
    const char *end;
} ArrayMember;

static int find_array(const char *key, const char *start, const char *end,
                      void *context) {
    ArrayMember *member = context;
    if (strcmp(key, member->key)) {
        return 0;
    }
    if (member->start || *start != '[') {
        return -1;
    }

    member->start = start;
    member->end = end;
    return 0;
}

static int catalog_version(const char *start, const char *end, void *context) {
    VersionList *list = context;
    if (list->count >= MAX_REPO_VERSIONS) {
        return 0;
    }

    RepoVersion release = {0};
    if (json_extract_string(start, end, "version",
                            release.version, sizeof(release.version)) ||
        json_extract_string(start, end, "filename",
                            release.filename, sizeof(release.filename)) ||
        json_extract_string(start, end, "url",
                            release.url, sizeof(release.url))) {
        return 0;
    }

    int checksum_status = json_extract_string(start, end, "checksum",
                                              release.checksum, sizeof(release.checksum));
    if (checksum_status != JSON_STRING_OK && checksum_status != JSON_STRING_MISSING) {
        return 0;
    }

    json_extract_string(start, end, "last_update",
                        release.last_update, sizeof(release.last_update));
    json_extract_string(start, end, "source_direct",
                        release.source_direct, sizeof(release.source_direct));
    add_version(list, &release);
    return 0;
}

typedef struct {
    VersionList list;
    int matched;
} CatalogList;

static int catalog_item(const char *start, const char *end, void *context) {
    CatalogList *catalog = context;
    VersionList *list = &catalog->list;
    char id[128];
    char name[128];

    json_extract_string(start, end, "id", id, sizeof(id));
    if (!id[0]) {
        if (json_extract_string(start, end, "name", name, sizeof(name))) {
            return 0;
        }
        slot_slug(name, id, sizeof(id));
    }

    if (strcmp(id, list->entry->id)) {
        return 0;
    }

    if (catalog->matched) {
        return -1;
    }

    catalog->matched = 1;

    ArrayMember versions = {.key = "versions"};
    if (json_visit_object(start, end, find_array, &versions)) {
        return -1;
    }

    if (!versions.start) {
        list->count = SIZE_MAX;
        return 0;
    }
    return json_visit_array(versions.start, versions.end, catalog_version, list);
}

size_t catalog_versions(const char *json, const RepoPayload *entry, RepoVersion *out) {
    if (!json || !entry || !out || !repository_entry_valid(entry)) {
        return 0;
    }

    CatalogList catalog = {.list = {entry, out, 0}};
    const char *end = json + strlen(json);

    while (json < end && isspace((unsigned char)*json)) {
        json++;
    }

    if (json < end && *json == '{') {
        ArrayMember items = {.key = "payloads"};
        if (json_visit_object(json, end, find_array, &items) || !items.start) {
            return 0;
        }
        json = items.start;
        end = items.end;
    }

    return json_visit_array(json, end, catalog_item, &catalog) ? 0 : catalog.list.count;
}

typedef struct {
    char owner[40];
    char repo[101];
    char tag[64];
    char file[256];
} GitHubAsset;

/* Only plain, unescaped path components. Never follow URLs from release JSON. */
static int safe_component(const char *component) {
    if (!*component || *component == '.' || strstr(component, "..")) {
        return 0;
    }

    for (; *component; component++) {
        if (!isalnum((unsigned char)*component) && !strchr("._-", *component)) {
            return 0;
        }
    }
    return 1;
}

static int github_asset(const RepoPayload *entry, GitHubAsset *asset) {
    char trailing_character;
    if (!repository_entry_valid(entry)) {
        return -1;
    }

    const char *download = *entry->source_direct ? entry->source_direct : entry->url;

    if (sscanf(download,
               "https://github.com/%39[^/]/%100[^/]/releases/download/%63[^/]/%255[^/]%c",
               asset->owner, asset->repo, asset->tag, asset->file,
               &trailing_character) != 4 ||
        !safe_component(asset->owner) ||
        !safe_component(asset->repo) ||
        !safe_component(asset->tag) ||
        !safe_component(asset->file) ||
        strcmp(asset->tag, entry->version)) {
        return -1;
    }

    const char *extension = strrchr(asset->file, '.');
    return extension && (!strcasecmp(extension, ".elf") || !strcasecmp(extension, ".bin"))
        ? 0 : -1;
}

int github_versions_url(const RepoPayload *entry, char *url, size_t size) {
    GitHubAsset asset;
    if (!url || !size || github_asset(entry, &asset)) {
        return -1;
    }

    int length = snprintf(url, size,
                          "https://api.github.com/repos/%s/%s/releases?per_page=50",
                          asset.owner, asset.repo);
    return length > 0 && (size_t)length < size ? 0 : -1;
}

typedef struct {
    VersionList list;
    GitHubAsset current;
    RepoVersion release;
} GitHubList;

/* A platform number embedded in a word or a longer number isn't a version. */
static const char *version_token(const char *file, const char *tag) {
    size_t length = strlen(tag);
    for (const char *match = strstr(file, tag); match; match = strstr(match + 1, tag)) {
        if (match != file && isalnum((unsigned char)match[-1]) &&
            match[-1] != 'v' && match[-1] != 'V') {
            continue;
        }
        
        if (!isalnum((unsigned char)match[length])) {
            return match;
        }
    }
    return NULL;
}

/* Preserve the exact build variant, including any fixed suffix. */
static int release_filename(const GitHubAsset *current, RepoVersion *release) {
    const char *current_tag = current->tag;
    const char *release_tag = release->version;
    const char *token = version_token(current->file, current_tag);

    if (!token && (*current_tag == 'v' || *current_tag == 'V') &&
        isdigit((unsigned char)current_tag[1])) {
        current_tag++;
        if (*release_tag == 'v' || *release_tag == 'V') {
            release_tag++;
        }
        token = version_token(current->file, current_tag);
    }
    if (!token) {
        strcpy(release->filename, current->file);
        return 0;
    }

    int length = snprintf(release->filename, sizeof(release->filename), "%.*s%s%s",
                          (int)(token - current->file), current->file,
                          release_tag, token + strlen(current_tag));
    return length > 0 && (size_t)length < sizeof(release->filename) ? 0 : -1;
}

static int github_file(const char *start, const char *end, void *context) {
    GitHubList *github = context;
    RepoVersion *release = &github->release;
    char name[256];
    char digest[72];
    char url[1024];

    if (json_extract_string(start, end, "name", name, sizeof(name)) ||
        strcmp(name, release->filename) ||
        json_extract_string(start, end, "browser_download_url", url, sizeof(url)) ||
        strcmp(url, release->url) ||
        json_extract_string(start, end, "digest", digest, sizeof(digest)) ||
        strncmp(digest, "sha256:", 7) ||
        strlen(digest + 7) != 64) {
        return 0;
    }

    strcpy(release->checksum, digest + 7);
    add_version(&github->list, release);
    return 0;
}

static int release_member(const char *key, const char *start, const char *end,
                          void *context) {
    if (!strcmp(key, "draft") && *start != 'f') {
        return -1;
    }
    return find_array(key, start, end, context);
}

static int github_release(const char *start, const char *end, void *context) {
    GitHubList *github = context;
    RepoVersion *release = &github->release;
    ArrayMember assets = {.key = "assets"};

    if (github->list.count >= MAX_REPO_VERSIONS ||
        json_visit_object(start, end, release_member, &assets) ||
        !assets.start ||
        json_extract_string(start, end, "tag_name",
                            release->version, sizeof(release->version)) ||
        !safe_component(release->version) ||
        !strcmp(release->version, github->current.tag) ||
        release_filename(&github->current, release)) {
        return 0;
    }

    int length = snprintf(release->url, sizeof(release->url),
                          "https://github.com/%s/%s/releases/download/%s/%s",
                          github->current.owner, github->current.repo,
                          release->version, release->filename);
    if (length <= 0 || (size_t)length >= sizeof(release->url)) {
        return 0;
    }

    strcpy(release->source_direct, release->url);
    json_extract_string(start, end, "published_at",
                        release->last_update, sizeof(release->last_update));
    release->last_update[10] = '\0';
    return json_visit_array(assets.start, assets.end, github_file, github);
}

size_t github_versions(const char *json, const RepoPayload *entry, RepoVersion *out) {
    GitHubList github = {.list = {entry, out, 0}};
    if (!json || !out || github_asset(entry, &github.current) ||
        json_visit_array(json, json + strlen(json), github_release, &github)) {
        return SIZE_MAX;
    }
    return github.list.count;
}
