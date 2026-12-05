#ifndef SOURCES_H
#define SOURCES_H

#include <stddef.h>
#include "repository.h"

/* List all configured sources as complete JSON. Returns 0, or -1 on failure. */
int sources_list_json(char *buf, size_t size);

/* Replace the sources list from a JSON POST body. */
int sources_save(const char *json, size_t len);

/* Add a new source by URL. On success, msg_buf receives the source name. */
int sources_add(const char *url, char *msg_buf, size_t msg_size);

/* Remove a source by index. Index 0 (default) cannot be removed. */
int sources_remove(int index, char *msg_buf, size_t msg_size);

/* Ensure a source repository cache is fresh by URL */
int sources_ensure_fresh(const char *url, int force_refresh);

/* Build multi-source repository JSON (grouped by source).
 * Returns complete bytes written, or 0 on serialization failure. */
size_t sources_multi_repository_list_json(char *buf, size_t size, int force_refresh);

/* Cached icon catalog for a configured source ID; no remote URL accepted. */
size_t sources_icons_json(const char *source_id, char *buf, size_t size);
int sources_clear_cache(void);

/* Unified repository install pipeline.
 * Finds entry by id in source cache (refreshing if missing or on error).
 * Handles conflicts, mode=replace|keep_both, and downloads to slot/.part before commit. */
int sources_repo_install(const char *source_url, const char *id,
                         const char *mode, const char *replace_slot,
                         char *out_json, size_t out_size);

/* Why an install failed, for callers that report it (the payload API). */
enum {
    SOURCES_INSTALL_FAILED = 1,          /* anything else: storage, validation, ... */
    SOURCES_INSTALL_BUSY,                /* another install or update is running */
    SOURCES_INSTALL_NOT_IN_CATALOG,      /* the source no longer lists the id */
    SOURCES_INSTALL_DOWNLOAD_FAILED      /* download or checksum failed; nothing changed */
};
/* sources_repo_install, but fails with SOURCES_INSTALL_BUSY instead of waiting
 * for another install. On failure *failure says why (out_json may be empty). */
int sources_repo_install_nowait(const char *source_url, const char *id,
                                const char *mode, const char *replace_slot,
                                char *out_json, size_t out_size, int *failure);

/* The configured source an installed copy came from. The old official catalog
 * URL maps to the official source. Returns 0 and copies its current URL and
 * name, -1 when no configured source matches, -2 when sources can't be read. */
int sources_find_configured(const char *source_url, char *url, size_t url_size,
                            char *name, size_t name_size);

/* refresh=1 forces a download unless the last one is more recent than this. */
#define SOURCES_FORCED_REFRESH_MIN_SECONDS 120

typedef struct {
    RepoPayload entry;   /* valid when the lookup returns SOURCES_LOOKUP_FOUND */
    long checked_at;     /* time of the last successful catalog download, 0 if unknown */
    int stale;           /* a refresh was due but failed; an older cache was used */
} SourcesCatalogLookup;
enum { SOURCES_LOOKUP_FOUND = 0, SOURCES_LOOKUP_MISSING = 1, SOURCES_LOOKUP_UNAVAILABLE = -1 };

/* Look up one id in one source's catalog, refreshing it the way the UI does
 * (when the cache is older than REPOSITORY_REFRESH_INTERVAL_SEC). */
int sources_catalog_lookup(const char *url, const char *id, int refresh, SourcesCatalogLookup *out);

enum {
    SOURCE_GIT_NONE = 0,
    SOURCE_GIT_GITHUB = 1,
    SOURCE_GIT_GITLAB = 2,
    SOURCE_GIT_GITEA = 3
};

/* Parse a direct Git repository URL (GitHub, GitLab, or Gitea/Forgejo).
 * Returns 0 on match (setting *kind), -1 otherwise. */
int sources_git_parse_url(const char *url, char *host, size_t host_size,
                          char *owner, size_t owner_size,
                          char *repo, size_t repo_size, int *kind);

/* Convert a GitHub, Gitea/Forgejo, or GitLab Releases API JSON response
 * into a standard Payload Manager catalog JSON document. Caller must free *out_json.
 * Returns 0 on success with >= 1 .elf/.bin asset, -1 otherwise. */
int sources_git_release_to_catalog(const char *json, size_t json_size, int kind,
                                   const char *host, const char *owner, const char *repo,
                                   char **out_json, size_t *out_size);

#endif
