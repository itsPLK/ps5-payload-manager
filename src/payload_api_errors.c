/* Payload API error codes and their HTTP statuses (PAYLOAD_API.md, "Errors").
 * Separate from payload_api.c so the HTTP layer can be tested on its own. */
#include "payload_api.h"

#include <string.h>

#include "json_helpers.h"

static const struct { const char *code; int status; } api_errors[] = {
    {"bad_request", 400}, {"forbidden", 403}, {"api_disabled", 403},
    {"not_found", 404}, {"not_installed", 404}, {"not_in_catalog", 404},
    {"method_not_allowed", 405},
    {"ambiguous_slot", 409}, {"busy", 409}, {"local_slot", 409},
    {"source_removed", 409}, {"not_allowed", 409},
    {"launch_failed", 500}, {"internal_error", 500},
    {"download_failed", 502},
};

int payload_api_error(const char *code, const char *message, char *out, size_t size) {
    int status = 500;
    for (size_t i = 0; i < sizeof(api_errors) / sizeof(api_errors[0]); i++)
        if (!strcmp(api_errors[i].code, code)) status = api_errors[i].status;
    char escaped[6 * 256];
    JsonListBuilder jb = { out, size, 0, 1, 0 };
    json_escape_checked(&jb, message, escaped, sizeof(escaped));
    json_append(&jb, "{\"ok\":false,\"error\":\"%s\",\"message\":\"%s\"}", code, escaped);
    if (jb.error && size) out[0] = '\0';
    return status;
}
