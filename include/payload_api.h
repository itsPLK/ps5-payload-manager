#ifndef PAYLOAD_API_H
#define PAYLOAD_API_H

#include <stddef.h>

/* Public payload API, /api/v1/ (see PAYLOAD_API.md). This is a stable
 * contract: within v1, only add endpoints, optional parameters, response
 * fields and error codes. Bump PAYLOAD_API_LEVEL with every addition. */

#define PAYLOAD_API_PREFIX "/api/v1/"
#define PAYLOAD_API_LEVEL 1
#define PAYLOAD_API_RESPONSE_SIZE 262144

/* Each function writes a complete JSON body into out and returns the HTTP
 * status. Input is untrusted query-string data; NULL means "not given". */
int payload_api_info(int enabled, char *out, size_t size);
int payload_api_status(const char *id, const char *refresh, char *out, size_t size);
int payload_api_update(const char *id, const char *slot, char *out, size_t size);
int payload_api_launch(const char *id, const char *slot, char *out, size_t size);

/* Error body for a code from PAYLOAD_API.md; returns its HTTP status. */
int payload_api_error(const char *code, const char *message, char *out, size_t size);

#endif
