#ifndef UPDATE_RULES_H
#define UPDATE_RULES_H

/* "Is there an update" rules for installed catalog payloads.
 *
 * These must give the same answers as the web UI
 * (frontend/src/utils/versions.js compareVersions and
 * frontend/src/utils/payloadStatus.js getPayloadStatus). Both sides run the
 * shared cases in tests/fixtures/update_status_cases.json; change them
 * together. slot_version_compare() is a different, stricter function used for
 * self-updates and is intentionally not used here. */

/* Port of compareVersions(a, b, lastUpdateA, lastUpdateB).
 * NULL and "" count as missing. Returns 1 if a > b, -1 if a < b, 0 if equal. */
int update_rules_compare(const char *a, const char *b,
                         const char *last_update_a, const char *last_update_b);

typedef enum {
    UPDATE_RULES_INSTALLED = 0, /* catalog and installed copy are the same */
    UPDATE_RULES_UPDATE = 1,    /* catalog is newer, or same version with another checksum */
    UPDATE_RULES_OLDER = 2      /* catalog is older than the installed copy */
} UpdateRulesStatus;

UpdateRulesStatus update_rules_status(const char *catalog_version, const char *catalog_last_update,
                                      const char *catalog_checksum,
                                      const char *installed_version, const char *installed_last_update,
                                      const char *installed_checksum);

#endif
