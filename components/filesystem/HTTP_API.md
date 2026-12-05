# filesystem: HTTP API reference

> **Implemented (2026-07-03; FULL file manager 2026-07-04)** by the
> `api_http` glue (`api_http_fs.c`), live-verified round trip (upload →
> list → byte-identical download → delete → 404).
> Conventions: `components/HTTP_API.md` §1.
> The write surface (upload/delete/mkdir) was un-deferred by meatpi
> 2026-07-04 for the UI file manager: v1 trust model is the AP-mode setup
> UI (no auth yet); revisit rate limits/auth with the auth story. The
> settings partition is NOT reachable through this API (separate partition,
> separate owner: fault isolation holds).

## GET /api/fs/list?path={logical-path}

Enumerate a directory. Exists chiefly so the settings UI can implement the
schema `format:"file"` picker (a file-typed setting shows a dropdown of
candidates).

**Query**: `path`, a logical filesystem path (`/data/...` internal flash,
`/sd/...` SD card). Validated by the component's own `fs_path_resolve` rules
(no `..`, no `//`, known prefix, < 128 chars).

**Response 200**
```json
{
  "path": "/data/web",
  "entries": [
    { "name": "icons",      "dir": true,  "size": 0 },
    { "name": "index.html", "dir": false, "size": 4823 }
  ]
}
```

**Errors**
| Code | Body | When |
|---|---|---|
| 400 | `{"error":"invalid path"}` | fails path validation |
| 404 | `{"error":"not found"}` | directory doesn't exist |
| 503 | `{"error":"backend unavailable"}` | `/sd/...` while no card is mounted |

## GET /api/fs/info?path={prefix}

Capacity of the backend owning the prefix (for a storage gauge in the UI).

**Query**: `path`, `/data` (internal flash) or `/sd` (once external_storage
exists).

**Response 200**
```json
{ "total": 6029312, "used": 32768 }
```
Bytes, whole numbers (JSON doubles carry them exactly up to 2^53; the 16 GB
bench card answers `{ "total": 15923707904, "used": 86294528 }`). Until
2026-10-11 the firmware passed them through a 32-bit `size_t`, so a 32 GB
card read as 976.48 MB and the bench card as 2.83 GB (issue #982).
**Errors**: 400 invalid path; 503 backend unavailable.

## GET /api/fs/download?path={file}

Download any file (logs, configs, captures), streamed in 1 KB chunks with
`Content-Type: application/octet-stream` and
`Content-Disposition: attachment; filename="<basename>"` so the browser
saves it. **Errors**: 400 invalid path / 404 not found / 409 `file in use`
(an existing file another task holds open for writing, FATFS `FS_LOCK`;
the data logger's active file until its gate is paused, 2026-09-07).

## POST /api/fs/upload?path={target-file}

Upload a file of any type to `path`. Two body forms, auto-detected:
`multipart/form-data` (the HTML `<input type=file>` path, the first file
part is taken) or a raw body. The image is staged in PSRAM (limit **2 MB**
per file) and committed with `filesystem_write`: **atomic** (temp+rename):
a power cut mid-upload never leaves a torn file; missing parent directories
are created.

**Response 200** `{"ok":true,"size":36,"path":"/data/ui/testfile.txt"}`
**Errors**: 400 invalid path/no file part/interrupted; 404 a folder this
API never reaches (below); 413 over the 2 MB limit; 503 backend
unavailable.

A client that sends nothing for 30 s in the middle of the body counts as
interrupted (2026-12-06): 400, nothing is kept, and the server closes the
connection. Until then the server waited for as long as the connection
lived, and one request holds the whole web server.

## DELETE /api/fs/file?path={file-or-empty-dir}

**Response 200** `{"ok":true}`; 404 when missing.

## POST /api/fs/mkdir?path={dir}

Creates the directory and any missing parents. **Response 200**
`{"ok":true}`.

## Folders this API never reaches

`/data/certs`, `/data/backups` and `/sd/backups` (and everything under
them) hold key material: the certificate sets and the device's own backup
copies. Every route here answers **404 `not found`** for a path in them, as
for a path that does not exist, and a listing of the parent leaves them
out (`filesystem_api_hidden()`). Certificates go through `/api/certs`, the
copies through the backup routes.

`/data/seclog` is treated the same way since 2026-12-04: it holds the
security log's files, which no route may read, replace or delete
(`GET /api/security/log` reads the log; nothing erases it).

## Folders whose files are recorded data (2026-12-05)

`/sd/logs` holds what the data logger wrote: the logged values, CAN frames,
GPS positions. `filesystem_api_recorded()` says so for a path in it, and
the routes of `api_http` file a record in the security log with the
file's name and the sender's address: `data_read` (its class `data`) for a
download, `data_deleted` (a change) for a delete and for an upload that
replaced a file. The routes answer as before; an upload that replaces no
file and a file in any other folder file nothing.

Until 2026-12-03 the upload route did not ask: `POST
/api/fs/upload?path=/data/certs/<set>/client.crt` stored the file, and the
set had a certificate part nobody gave it through the certificate routes
(reading and deleting there were refused all along). It answers 404 now,
before it reads the body. Bench: leg b2 of `.\test.ps1 backup` in the
firmware repo.

## Flash-wear note

Uploads/deletes are user-initiated (UI clicks): no polling writer exists
behind this API. Anything automated writing through it must batch and
rate-limit per Coding Standard §2/§9.
