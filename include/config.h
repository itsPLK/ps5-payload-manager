#ifndef CONFIG_H
#define CONFIG_H

#include <stddef.h>

/* Consolidated configuration state for pldmgr_config.txt */
typedef struct PldmgrConfig {
    int  autoload_enabled;       /* Default: 0  (off) */
    long last_repository_update; /* Default: 0 */
    int  auto_browser_open;      /* Default: 1  (on) */
    int  autoload_return_to_dashboard; /* Default: 0 (off) */
    int  autoload_return_home;   /* Default: 0 (off) */
    int  autoload_delay;         /* Default: 5  (seconds) */
    int  kill_disc_player;       /* Default: 1  (on) */
    int  scan_usb_payloads;      /* Default: 0  (off) */
    int  auto_install_app;       /* Default: 1  (on) */
    int  show_dashboard_icons;   /* Default: 1  (on) */
    int  multi_sources_enabled;  /* Default: 0  (off) */
    int  payload_api_enabled;    /* Default: 1  (on)  /api/v1/, see PAYLOAD_API.md */
} PldmgrConfig;

/* Read all config values from PLDMGR_CONFIG_PATH.
 * Missing file / keys → defaults above. */
void config_read(PldmgrConfig *cfg);

/* Write all config values to PLDMGR_CONFIG_PATH.
 * Returns 0 on success, -1 on failure. */
int config_write(const PldmgrConfig *cfg);

/* Read a single boolean (0/1) key from the config file.
 * Returns default_val if the key or file is missing. */
int config_read_bool(const char *key, int default_val);

enum { CONFIG_INVALID = -2 };

/* Apply a JSON config update sent from the frontend /set_config route.
 * Handles AUTOLOAD_ENABLED, AUTO_BROWSER_OPEN, AUTOLOAD_DELAY,
 * KILL_DISC_PLAYER_ON_STARTUP, SCAN_USB_PAYLOADS, AUTO_INSTALL_APP,
 * MULTI_SOURCES_ENABLED, SHOW_DASHBOARD_ICONS, AUTOLOAD_RETURN_TO_DASHBOARD,
 * AUTOLOAD_RETURN_HOME, PAYLOAD_API_ENABLED,
 * AUTOLOAD_LIST, AUTOLOAD_PROFILES, and LAST_AUTOLOAD_PROFILE.
 * Booleans must be JSON booleans; delay is an integer from 0 to 3600 seconds.
 * Returns 0, CONFIG_INVALID for bad input, or -1 for persistence failure.
 * All input is validated first; each file publishes atomically, but a multi-file
 * I/O failure may retain earlier publications. */
int config_handle_set_json(const char *json_data);

/* Upsert a single key=value line in the config file.
 * Returns 0 on success, -1 on failure. */
int config_upsert_value(const char *key, const char *value);

/* Read the LAST_REPOSITORY_UPDATE timestamp from the config file.
 * Sets *out_ts to 0 if missing; returns -1 on read failure. */
int config_read_last_update(long *out_ts);

/* Write the LAST_REPOSITORY_UPDATE timestamp to the config file. */
int config_write_last_update(long ts);

/* Serialized, atomic replacement/removal of matching list entries. */
int config_update_list_entry(const char *path, const char *old_key, const char *new_key);

/* Favorites management */
int config_get_favorites_csv(char *out_buf, size_t max_size, int *out_file_exists);
int config_save_favorites_csv(const char *csv);
int pldmgr_favorites_update_entry(const char *old_key, const char *new_key);

/* Autoload profiles management */
#define AUTOLOAD_MAX_PROFILES 16
#define AUTOLOAD_PROFILE_ID_MAX 64
#define AUTOLOAD_PROFILE_NAME_MAX 64
#define AUTOLOAD_LIST_CAPACITY 4096

typedef struct {
    char id[AUTOLOAD_PROFILE_ID_MAX];
    char name[AUTOLOAD_PROFILE_NAME_MAX];
    char list[AUTOLOAD_LIST_CAPACITY];
} AutoloadProfile;

typedef struct {
    char last_profile[AUTOLOAD_PROFILE_ID_MAX];
    AutoloadProfile items[AUTOLOAD_MAX_PROFILES];
    size_t count;
    int has_profiles_file;
} AutoloadProfiles;

int config_load_autoload_profiles(AutoloadProfiles *out);
int config_save_autoload_profiles(const AutoloadProfiles *profiles);
int config_set_last_autoload_profile(const char *profile_id);
int config_update_autoload_profiles_entry(const char *old_key, const char *new_key);

#endif
