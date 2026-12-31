#pragma once

#include <stdint.h>

#include "repository.h"

#define MAX_REPO_VERSIONS 50

typedef struct {
    char version[64];
    char filename[256];
    char url[1024];
    char checksum[65];
    char last_update[64];
    char source_direct[1024];
} RepoVersion;

/* Caller provides MAX_REPO_VERSIONS slots. Results exclude the catalog entry.
 * SIZE_MAX requests upstream discovery only when the item omits versions. */
size_t catalog_versions(const char *json, const RepoPayload *entry, RepoVersion *out);

/* Returns 0 only when the catalog identifies a supported GitHub release asset. */
int github_versions_url(const RepoPayload *entry, char *url, size_t size);

/* SIZE_MAX indicates an invalid release list, distinct from an empty one. */
size_t github_versions(const char *json, const RepoPayload *entry, RepoVersion *out);
