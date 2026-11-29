# Payload API

> **Status: not released yet.** API level 1 is implemented but not yet in a
> release. Details may still change before the first release that ships it.

Payload Manager offers a small HTTP API so other payloads can check for and
install their own updates, and start installed payloads, without touching
Payload Manager's files.

**Do not read or write Payload Manager's or the autoloader's directories**
(`/data/pldmgr/`, `/data/ps5_autoloader/`, `/mnt/usbX/ps5_autoloader/`). Files
there have checksums, metadata and crash-safe writes that a direct write
bypasses, and a broken `ps5_autoloader/` breaks what runs after every jailbreak.
If you need something the API doesn't offer,
[open an issue](https://github.com/itsPLK/ps5-payload-manager/issues) and ask for it.

---

## Basics

- **Base URL:** `http://127.0.0.1:8084/api/v1/` from a payload on the console,
  or `http://<console-ip>:8084/api/v1/` from another device on the network.
- **Methods:** `GET` for reads (`info`, `status`), `POST` for actions
  (`update`, `launch`). Parameters go in the query string; `POST` has no body.
- **Required header on `POST`:** `X-PLDMGR-Request: 1`. Requests that carry an
  `Origin` or `Referer` from another site are rejected, so **call the API from
  your payload's own code, not from JavaScript in your payload's web page**. A
  page served on a different port is a different site to the browser. If your
  payload has a web UI, have the page call your payload's server, and your
  server call Payload Manager.
- **Responses** are JSON. Every response has `"ok": true` or `"ok": false`.
- **Access:** the API has the same trust model as Payload Manager's web UI:
  anyone on the local network can use it. Users can turn the API off in
  Payload Manager's settings (it is on by default).
- **Timeouts:** `status` with `refresh=1` and `update` download from the
  internet and can take tens of seconds. Use a generous timeout, and don't call
  them from a thread that has to stay responsive.

### Identifying your payload

Use your payload's **catalog id**: the `id` of your entry in the repository
JSON (see [Custom Repositories](CUSTOM_REPOSITORIES.md)). In the official
mirror every entry has an explicit `id`, e.g. `ps5-disk-space-analyzer`.
Build in the id; it never changes between versions.

Responses also contain **slot keys** such as `repo/ftpsrv@1a2b3c4d`. A slot key
names one installed copy. It is stable while that copy stays installed, but it
changes when the payload is reinstalled from another source. Use slot keys only
to pass a value from `status` back to `update` or `launch`; never store them or
build them into your payload.

---

## Versioning

- The path carries the major version: `/api/v1/`.
- Within v1, changes are **additive only**: new endpoints, new optional
  parameters, new response fields, new error codes. Nothing is removed or
  renamed, and no field changes meaning or type.
- **Ignore response fields you don't know.**
- Breaking changes would go to `/api/v2/`, with v1 kept working alongside it
  for a transition period.
- `info` reports an `api` level that increases with every addition. Check it
  before using an endpoint or parameter that was added later. Each endpoint
  below lists the level that introduced it.

---

## Errors

Failed requests return a non-2xx status and:

```json
{ "ok": false, "error": "not_installed", "message": "Payload is not installed" }
```

Branch on `error`. `message` is English text for logs and may change.

| `error` | HTTP | Meaning |
| :--- | :--- | :--- |
| `bad_request` | 400 | Missing or invalid parameter, e.g. an `id` that isn't a catalog id (the message shows the expected form), or both `id` and `slot`. |
| `forbidden` | 403 | Missing `X-PLDMGR-Request: 1` header, or a request from another site. |
| `api_disabled` | 403 | The user turned the API off. Tell them to enable it in Payload Manager's settings. |
| `not_found` | 404 | Unknown endpoint. Usually an older Payload Manager; check `info`. |
| `not_installed` | 404 | No installed copy matches `id` / `slot`. |
| `not_in_catalog` | 404 | The installed copy's source no longer lists this id. |
| `method_not_allowed` | 405 | Wrong HTTP method; the `Allow` header names the right one. |
| `ambiguous_slot` | 409 | Several installed copies match `id`. Pass `slot=` (see `status`). |
| `busy` | 409 | Another install or update is in progress. Try again later. |
| `local_slot` | 409 | The copy was uploaded or imported from USB, so it has no catalog to update from. |
| `source_removed` | 409 | The copy came from a source the user has since removed. |
| `not_allowed` | 409 | Payload Manager itself can't be managed through the API (any endpoint except `info`). |
| `download_failed` | 502 | The catalog or payload couldn't be downloaded, or the checksum didn't match. Nothing was changed. |
| `launch_failed` | 500 | The payload is stored but couldn't be started. |
| `internal_error` | 500 | Anything else, e.g. a storage error. |

---

## Endpoints

### `GET /api/v1/info`

*API level 1.* Version information. Works even when the API is turned off, so
a payload can tell the user why other calls fail.

```json
{ "ok": true, "version": "0.7.0", "api": 1, "enabled": true }
```

| Field | Meaning |
| :--- | :--- |
| `version` | Payload Manager version. |
| `api` | API level. |
| `enabled` | `false` if the user turned the API off; every other endpoint then returns `api_disabled`. |

### `GET /api/v1/status?id=<catalog id>[&refresh=1]`

*API level 1.* Lists the installed copies of a payload and whether updates are
available.

| Parameter | Meaning |
| :--- | :--- |
| `id` | Catalog id. Required. |
| `refresh` | `1` forces a fresh download of each relevant catalog. Rate-limited: within 2 minutes of the previous download the cached copy is used. Use it for a "Check now" button, not on every start. |

Payload Manager refreshes only the catalogs of the sources the matching copies
were installed from. Without `refresh=1` a catalog is downloaded again once
the cached copy is 3 hours old.

```json
{
  "ok": true,
  "id": "ps5-disk-space-analyzer",
  "installed": true,
  "slots": [
    {
      "slot": "repo/ps5-disk-space-analyzer@1a2b3c4d",
      "kind": "repo",
      "source_name": "Official Repository",
      "source_url": "https://itsplk.github.io/ps5-payloads-mirror/payloads_v2.json",
      "installed_version": "v1.0.0",
      "latest_version": "v1.0.1",
      "update_available": true,
      "updatable": true,
      "catalog_checked_at": "2026-11-29T14:02:11Z",
      "stale": false
    }
  ]
}
```

| Field | Meaning |
| :--- | :--- |
| `installed` | `true` if at least one copy is installed. |
| `slots[].slot` | Slot key, for `update` / `launch` `slot=`. |
| `slots[].kind` | `repo` (installed from a catalog) or `local` (uploaded or imported from USB). |
| `slots[].installed_version` | Installed version. Empty for `local`. |
| `slots[].latest_version` | Version in the source's catalog. Absent for `local`, or when the id is no longer in the catalog. |
| `slots[].update_available` | `true` when `update` would install something. Same rules as the **Update** button in Payload Manager: a newer version, or the same version with a different checksum. |
| `slots[].updatable` | `false` when `update` will refuse this copy; `reason` then holds the error code it would return (`local_slot`, `source_removed`, `not_in_catalog`, or `internal_error` if the sources can't be read). |
| `slots[].catalog_checked_at` | When the catalog used for this answer was downloaded. |
| `slots[].stale` | `true` when a refresh was due but the download failed and an older cached catalog was used, or when no catalog could be downloaded at all (`latest_version` is then absent). Show "couldn't check for updates", not "up to date". |

`local` copies are listed when their file name matches the id. That is a guess,
which is why they are never updated through the API.

When nothing is installed: `{ "ok": true, "id": "...", "installed": false, "slots": [] }`.

### `POST /api/v1/update?id=<catalog id>` or `?slot=<slot key>`

*API level 1.* Does what the **Update** button in Payload Manager does:
downloads the newer version from the source the copy was installed from,
verifies the checksum, and replaces the stored file. Autoload entries,
favorites and folders keep pointing at the payload. It doesn't start the new
version (see `launch`), and doesn't stop a running copy.

| Parameter | Meaning |
| :--- | :--- |
| `id` | Catalog id. Fails with `ambiguous_slot` if several copies are installed. |
| `slot` | A slot key from `status`. Use instead of `id`. |

```json
{
  "ok": true,
  "updated": true,
  "slot": "repo/ps5-disk-space-analyzer@1a2b3c4d",
  "previous_version": "v1.0.0",
  "version": "v1.0.1"
}
```

- When there is nothing to update, the call succeeds with `"updated": false`.
- It never installs an older version, and never installs a payload that isn't
  installed yet.
- The slot key stays the same after an update, except for a copy installed
  from the official mirror's old catalog URL: it moves to the current official
  slot, and `slot` in the response is the new key.
- If the call fails, the stored payload is unchanged.
- If your request times out, the update may still finish. Call `status` to see
  the result.
- The user sees a notification, and the update is written to Payload Manager's
  log.

### `POST /api/v1/launch?id=<catalog id>` or `?slot=<slot key>`

*API level 1.* Starts an installed payload.

| Parameter | Meaning |
| :--- | :--- |
| `id` | Catalog id. Fails with `ambiguous_slot` if several copies are installed. |
| `slot` | Any slot key from `status`, including `local` copies. |

```json
{ "ok": true, "slot": "repo/ps5-disk-space-analyzer@1a2b3c4d", "version": "v1.0.1" }
```

The call returns once the payload has been started. **Payload Manager never
stops running payloads.** Launching a payload that is already running starts a
second copy, so your payload has to deal with an older copy of itself (see
below).

---

## Updating your own payload

1. `GET status?id=<your id>`. If `update_available` is `true`, show
   "Version X available" and an **Update** button.
2. When the user taps it, `POST update?id=<your id>` (or `slot=` from step 1).
3. `POST launch` with the same `id` or `slot`.
4. The new copy starts while the old one may still be running.

**Payload Manager never stops running payloads**, so dealing with the old copy
is up to your payload. One way is what Payload Manager does for itself on
startup ([`src/main.c`](src/main.c)): the new copy names its process, stops
any other process with the same name, and only then opens its port.

### Example request in C

```c
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* Sends a request to Payload Manager and reads the response into `out`.
 * Returns the number of bytes read, or -1. `out` holds headers + JSON body. */
static int pldmgr_request(const char *method, const char *path_and_query,
                          char *out, size_t out_size) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct timeval tv = { .tv_sec = 120 };          /* updates can take a while */
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(8084) };
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) { close(fd); return -1; }

    char req[512];
    int n = snprintf(req, sizeof(req),
        "%s /api/v1/%s HTTP/1.1\r\nHost: 127.0.0.1:8084\r\n"
        "X-PLDMGR-Request: 1\r\nContent-Length: 0\r\nConnection: close\r\n\r\n",
        method, path_and_query);
    if (n <= 0 || (size_t)n >= sizeof(req) || write(fd, req, (size_t)n) != n) {
        close(fd); return -1;
    }
    size_t total = 0;
    ssize_t r;
    while (total + 1 < out_size && (r = read(fd, out + total, out_size - 1 - total)) > 0)
        total += (size_t)r;
    out[total] = '\0';
    close(fd);
    return (int)total;
}

/* pldmgr_request("GET",  "status?id=ps5-disk-space-analyzer", buf, sizeof(buf));
 * pldmgr_request("POST", "update?id=ps5-disk-space-analyzer", buf, sizeof(buf));
 * pldmgr_request("POST", "launch?id=ps5-disk-space-analyzer", buf, sizeof(buf)); */
```

URL-encode `slot` values: they contain `/` and `@`.
