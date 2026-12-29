#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sources.h"
#include "repository.h"

/* Minimal stubs for unused symbols pulled from sources.c when linking on host */
int config_write_last_update(long ts) { (void)ts; return 0; }
int autoload_rename(const char *old_id, const char *new_id) { (void)old_id; (void)new_id; return 0; }
int payload_mgr_favorites_rename(const char *old_id, const char *new_id) { (void)old_id; (void)new_id; return 0; }
int app_config_is_multi_sources_enabled(void) { return 1; }

static const char *kind_name(int k) {
    if (k == SOURCE_GIT_GITHUB) return "github";
    if (k == SOURCE_GIT_GITLAB) return "gitlab";
    if (k == SOURCE_GIT_GITEA) return "gitea";
    return "none";
}

static int parse_kind(const char *s) {
    if (strcmp(s, "github") == 0) return SOURCE_GIT_GITHUB;
    if (strcmp(s, "gitlab") == 0) return SOURCE_GIT_GITLAB;
    if (strcmp(s, "gitea") == 0) return SOURCE_GIT_GITEA;
    return SOURCE_GIT_NONE;
}

static int run_url_case(const char *url) {
    char host[128] = "", owner[128] = "", repo[128] = "";
    int kind = SOURCE_GIT_NONE;
    int rc = sources_git_parse_url(url, host, sizeof(host), owner, sizeof(owner),
                                   repo, sizeof(repo), &kind);
    if (rc == 0) {
        printf("OK\t%s\t%s\t%s\t%s\n", kind_name(kind), host, owner, repo);
    } else {
        printf("NO\n");
    }
    return 0;
}

static int run_convert_case(const char *kind_str, const char *host, const char *owner, const char *repo) {
    size_t cap = 65536, len = 0;
    char *buf = malloc(cap);
    if (!buf) return 1;
    size_t n;
    while ((n = fread(buf + len, 1, cap - len - 1, stdin)) > 0) {
        len += n;
        if (cap - len - 1 == 0) {
            cap *= 2;
            char *next = realloc(buf, cap);
            if (!next) { free(buf); return 1; }
            buf = next;
        }
    }
    buf[len] = '\0';

    char *catalog = NULL;
    size_t catalog_size = 0;
    int rc = sources_git_release_to_catalog(buf, len, parse_kind(kind_str),
                                            host, owner, repo, &catalog, &catalog_size);
    free(buf);
    if (rc != 0) return 2;

    RepoPayload *items = NULL;
    size_t count = 0;
    if (parse_repository_payloads(catalog, &items, &count) != 0 || count == 0) {
        free(items);
        free(catalog);
        return 3;
    }
    free(items);
    fwrite(catalog, 1, catalog_size, stdout);
    free(catalog);
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "url") == 0) {
        return run_url_case(argv[2]);
    }
    if (argc == 6 && strcmp(argv[1], "convert") == 0) {
        return run_convert_case(argv[2], argv[3], argv[4], argv[5]);
    }
    fprintf(stderr, "usage: %s url <url> | convert <kind> <host> <owner> <repo>\n", argv[0]);
    return 1;
}
