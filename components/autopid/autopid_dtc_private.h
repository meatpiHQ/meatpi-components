/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file autopid_dtc_private.h
 * @brief The DTC part of autopid_private.h: the pure codecs (DTC, freeze
 *        frame, DTC database), the scan report and the engine / store /
 *        event declarations. A FRAGMENT: included by autopid_private.h
 *        only (it needs its base types); split out 2026-10-02 to keep
 *        both headers under the 700-line rule.
 */
#pragma once

#ifndef AP_NAME_LEN
#error "include autopid_private.h, not this fragment"
#endif

/* ---- pure: DTC codec (autopid_dtc_codec.c, host-tested; TASK_dtc.md §4) --
 * Mode 04 clears EVERYTHING (codes + readiness + MIL): OBD2 has no
 * per-code clear, so "clear specific DTCs" is a CONDITION on the whole
 * present set (always / if_any / if_only).                              */

#define AP_DTC_MAX       32     /* codes kept per category               */
#define AP_DTC_CODE_LEN  16     /* "SPN524287-31" + NUL: a WWH-OBD
                                   vehicle may report in the SAE J1939
                                   format (was 10 / "P0420-08" until
                                   2026-10-03, 6 / "P0420" until
                                   2026-07-22; FTB 0 omits the suffix so
                                   OBD- and UDS-sourced codes stay
                                   string-identical)                    */
#define AP_DTC_DB_CODE_LEN 10   /* a database keys on the 5-character
                                   J2012 code: its index keeps the old
                                   width (up to 20000 entries)          */

typedef enum
{
    AP_DTC_CLEAR_INVALID = 0,
    AP_DTC_CLEAR_ALWAYS,
    AP_DTC_CLEAR_IF_ANY,        /* >=1 listed code present               */
    AP_DTC_CLEAR_IF_ONLY,       /* every present code is listed          */
} ap_dtc_clear_mode_t;

/** 2-byte DTC -> "P0420" (bits 15-14 letter, 13-12 first digit). */
void ap_dtc_format(uint8_t hi, uint8_t lo, char out[AP_DTC_CODE_LEN]);

/** "P0420" -> 2 bytes; false on malformed input. Case-insensitive. */
bool ap_dtc_unformat(const char *code, uint8_t *hi, uint8_t *lo);

/** Parse a 43/47/4A payload (ap_resp_to_payload output, service echo
 *  first) into formatted codes. Skips 0x0000 padding pairs, tolerates a
 *  stripped count byte, keeps what fits in @p out_max.
 *  @return code count, or -1 when the service byte doesn't match. */
int ap_dtc_parse_codes(const uint8_t *payload, size_t len,
                       uint8_t service_resp,
                       char out[][AP_DTC_CODE_LEN], size_t out_max);

/** Union-merge @p src into @p dst (skip duplicates, keep order).
 *  @return the new dst count (<= dst_max). */
uint8_t ap_dtc_merge_codes(char dst[][AP_DTC_CODE_LEN], uint8_t n_dst,
                           size_t dst_max,
                           const char src[][AP_DTC_CODE_LEN],
                           uint8_t n_src);

/** Parse "41 01 AA .." -> MIL bit (A7) + stored count (A6..A0). */
bool ap_dtc_parse_mil(const uint8_t *payload, size_t len, bool *mil,
                      uint8_t *count);

/** Map a mode string (+ code list, for the default) to the enum;
 *  NULL/"" mode = always without codes, if_any with them. */
ap_dtc_clear_mode_t ap_dtc_clear_mode_parse(const char *mode,
                                            const char *codes);

/** Evaluate the clear condition against the present stored codes. */
bool ap_dtc_clear_allowed(const char present[][AP_DTC_CODE_LEN],
                          size_t n_present, const char *codes,
                          ap_dtc_clear_mode_t mode);

/* ---- pure: freeze-frame codec (TASK_dtc §14, OBD mode 02, frame 0) ------
 * Payload shapes are ap_resp_to_payloads output with the echo kept:
 * `42 <pid> <frame> <data…>`. Decode rides the standard-PID table
 * (autopid_std.c), byte semantics identical to the mode-01 expressions. */

#define AP_FRZ_MAX      24      /* decoded values kept per report        */
#define AP_FRZ_NAME_LEN 40      /* std-table param names                 */

typedef struct
{
    char  name[AP_FRZ_NAME_LEN];
    char  unit[AP_UNIT_LEN];
    float value;
} ap_frz_val_t;

/** Parse a `42 02 <frame> hi lo` payload -> the DTC that froze the frame
 *  (DTCFRZF). @return true only for a non-zero DTC (0x0000 = no frame
 *  stored: some ECUs answer zeros instead of NO DATA). */
bool ap_frz_dtc(const uint8_t *payload, size_t len,
                char out[AP_DTC_CODE_LEN]);

/** Parse a `42 <base> <frame> b0..b3` supported-PID bitmap payload for
 *  bitmap base @p pid (0x00/0x20/0x40…). MSB of b0 = PID base+1. */
bool ap_frz_bitmap(const uint8_t *payload, size_t len, uint8_t pid,
                   uint32_t *bitmap);

/** Decode a mode-02 value payload `[0x42, pid, frame, A, B, …]` via the
 *  standard-PID table (autopid_std.c owns the table; same byte indexing
 *  as ap_std_expression, value = raw*scale+offset). Appends decoded
 *  params to @p out starting at @p n. @return the new count (<= max). */
int ap_frz_decode(const uint8_t *payload, size_t len, ap_frz_val_t *out,
                  int n, int max);

/* ---- pure: DTC-database importer (autopid_dtc_db_codec.c, host-tested;
 * TASK_dtc_db.md §2). Canonical stored form: "#dtcdb1 <n>\n" then sorted
 * "CODE\tDESC\n" lines.                                                 */

#define AP_DTC_DB_MAX        8      /* databases                        */
#define AP_DTC_DB_NAME_LEN   25     /* cert-set-style names             */
#define AP_DTC_DB_FILE_MAX   (1024 * 1024)  /* upload cap               */
#define AP_DTC_DB_ENTRIES_MAX 20000
#define AP_DTC_DESC_MAX      95     /* description chars kept           */
/* the largest file the store writes: the header and AP_DTC_DB_ENTRIES_MAX
   lines of a code, a tab, the longest description and a newline. A .db
   file beyond it was put there by hand and is not taken for a database
   (2026-12-11: a text search reads a file from end to end) */
#define AP_DTC_DB_STORED_MAX \
    (32 + AP_DTC_DB_ENTRIES_MAX * (5 + 1 + AP_DTC_DESC_MAX + 1))
/* how long looked-up descriptions are kept without asking the files again
   (2026-12-11): a store or a delete through the routes ends it at once, a
   file changed by another way (the file routes, a backup put back, a card
   pushed in) shows after this time at the latest */
#define AP_DTC_DESC_CACHE_MS 30000

typedef struct
{
    char     code[AP_DTC_DB_CODE_LEN];
    uint32_t off;                   /* desc offset into scratch/buffer  */
    uint32_t seq;                   /* original order (dedup tiebreak)  */
    uint16_t len;                   /* desc length                      */
} ap_dtc_db_item_t;

/** Sniff + parse @p in (CSV/TSV/;-CSV/JSON-map/JSON-array/plain text)
 *  into scratch + a SORTED deduped item index (last duplicate wins).
 *  CONTRACT: @p scratch_cap must be >= in_len + AP_DTC_DESC_MAX + 16,
 *  the emitter checks per-entry headroom BEFORE writing (a smaller cap
 *  silently rejects the tail; bench-bitten 2026-07-08).
 *  @return entry count, or -1 (err filled; fmt_out = sniffed format). */
int ap_dtc_db_import(const char *in, size_t in_len, char *scratch,
                     size_t scratch_cap, ap_dtc_db_item_t *items,
                     size_t items_cap, char fmt_out[12], char *err,
                     size_t err_len);

/** Emit the canonical form. @return bytes written, 0 = out too small. */
size_t ap_dtc_db_serialize(const char *scratch,
                           const ap_dtc_db_item_t *items, int n,
                           char *out, size_t out_cap);

/** Index a canonical buffer (validates header + count).
 *  @return entry count or -1. Items' off/len point into @p buf. */
int ap_dtc_db_index(const char *buf, size_t len,
                    ap_dtc_db_item_t *items, size_t items_cap);

/** Picker query: code-prefix OR description-substring, both
 *  case-insensitive; empty/NULL q matches everything. */
bool ap_dtc_db_match(const char *code, const char *desc, size_t desc_len,
                     const char *q);

/* ---- pure: the on-demand database (autopid_dtc_db_find.c, 2026-12-03) --
 * A database is never held in RAM: its stored file is read where a lookup,
 * a search or a listing needs it.                                       */

/** Read @p len bytes at byte @p off of a stored file into @p buf.
 *  @return the bytes read (fewer at the end), 0 or less on an error. */
typedef int (*ap_dtc_db_read_at_t)(void *ctx, uint32_t off, char *buf,
                                   size_t len);

/** Look @p code (5 characters) up in a canonical file of @p file_len
 *  bytes by bisecting on byte offsets, reading about 110 bytes a probe.
 *  @p out (nullable) gets the description, cut to @p out_cap - 1.
 *  A torn or malformed line makes it "not found"; nothing is overrun. */
bool ap_dtc_db_find(ap_dtc_db_read_at_t read_at, void *ctx, size_t file_len,
                    const char *code, char *out, size_t out_cap);

/** A search that is a code prefix (case-insensitive ^[PBCU][0-3][0-9A-F]{0,3}$)
 *  looks at the codes only. @p out gets it upper-case, @p plen its length. */
bool ap_dtc_db_code_prefix(const char *q, char out[6], size_t *plen);

/** The byte offset of the first line whose code starts at or after
 *  @p prefix (@p plen characters, upper-case), by bisecting like
 *  ap_dtc_db_find; @p file_len when there is none; SIZE_MAX when the file
 *  is torn or the header is wrong. The lines from there on that still
 *  start with the prefix are the matches. */
size_t ap_dtc_db_lower_bound(ap_dtc_db_read_at_t read_at, void *ctx,
                             size_t file_len, const char *prefix,
                             size_t plen);

/** The canonical form in chunks of any size (1 byte included): the bytes
 *  of ap_dtc_db_serialize(), without the whole output in RAM. */
typedef struct
{
    const char *scratch;
    const ap_dtc_db_item_t *items;
    int    n;                       /* entries                           */
    int    next;                    /* the next entry to turn into a line */
    char   line[AP_DTC_DESC_MAX + 16];  /* the line being handed out     */
    size_t len;
    size_t pos;
} ap_dtc_db_ser_t;

void ap_dtc_db_ser_begin(ap_dtc_db_ser_t *st, const char *scratch,
                         const ap_dtc_db_item_t *items, int n);
/** Up to @p cap bytes of the output. @return the bytes written, 0 when
 *  all has been handed out (or @p cap is 0). */
size_t ap_dtc_db_ser_next(ap_dtc_db_ser_t *st, char *out, size_t cap);

/** An upper bound of the entries ap_dtc_db_import() can make of @p in
 *  (capped at AP_DTC_DB_ENTRIES_MAX), to size its index. JSON: a map or
 *  array entry takes 10 bytes at least; else a line takes 6 (5 code
 *  characters and a newline) and makes one entry at most. */
size_t ap_dtc_db_entries_bound(const char *in, size_t in_len);

/** The stored files found in the two folders. */
typedef struct
{
    char   name[AP_DTC_DB_NAME_LEN];
    bool   sd;                      /* on the card, else in the flash    */
    size_t size;                    /* file bytes                        */
    int    entries;                 /* header count, -1 = not read/torn  */
} ap_dbf_t;

typedef struct
{
    ap_dbf_t f[AP_DTC_DB_MAX];      /* the first AP_DTC_DB_MAX by name,
                                       the flash copy before the card's  */
    int      n;                     /* kept in f[]                       */
    int      total;                 /* every .db file seen (n + hidden)  */
    int      sd_total;              /* ... of them on the card           */
    int      too_large;             /* .db files over AP_DTC_DB_STORED_MAX:
                                       no database, in no other count    */
    int      sd_too_large;          /* ... of them on the card           */
    bool     sd_up;                 /* a card is mounted                 */
    bool     sd_error;              /* the card could not be listed      */
    const char *match;              /* a name to look for in EVERY file  */
    bool     has[2];                /* match: [0] in flash, [1] on card  */
} ap_dbf_set_t;

void ap_dtc_dbf_set_init(ap_dbf_set_t *set, const char *match);
/** Add one .db file: ordered by name (flash before card), only the first
 *  AP_DTC_DB_MAX kept, but every file counted in total and `has`. */
void ap_dtc_dbf_set_add(ap_dbf_set_t *set, const char *name, bool sd,
                        size_t size);

/* ---- pure: names and small decisions (autopid_dtc_db_names.c, 2026-12-11) -- */

/** A database's name: 1 to AP_DTC_DB_NAME_LEN - 1 characters of
 *  A-Z a-z 0-9 _ and -. No path can be made of one. */
bool ap_dtc_dbf_name_ok(const char *name);

/** What a folder entry is to the store. */
typedef enum
{
    AP_DBF_ENTRY_NO = 0,        /* a folder, no `<name>.db`, a bad name     */
    AP_DBF_ENTRY_DB,            /* a database: @p base is its name          */
    AP_DBF_ENTRY_TOO_LARGE,     /* `<name>.db` over AP_DTC_DB_STORED_MAX    */
} ap_dbf_entry_t;

/** Judge one entry of a database folder. @p base gets the name without
 *  ".db" for a database and for a file that is too large, "" otherwise. */
ap_dbf_entry_t ap_dtc_dbf_entry(const char *file, bool is_dir, size_t size,
                                char base[AP_DTC_DB_NAME_LEN]);

/** The 5 characters a database keys on: "P2463-1F" (a failure type from a
 *  UDS source) is "P2463". False for a code that is no such thing (a J1939
 *  "SPN110-0", anything shorter than 5). */
bool ap_dtc_dbf_base_code(const char *code, char base[6]);

/** Do descriptions looked up at @p at_ms under generation @p gen_then
 *  still hold at @p now_ms under @p gen_now? Not after a store or a delete
 *  (the generation moved), not after AP_DTC_DESC_CACHE_MS, not when the
 *  clock went back. */
bool ap_dtc_desc_cache_holds(bool valid, uint32_t gen_then, uint32_t gen_now,
                             int64_t at_ms, int64_t now_ms);

/** Decode a query value in place: `%XX` is its byte and `+` a space (a
 *  page sends "catalyst system" as `catalyst%20system`; the HTTP server
 *  hands the value over as it came). A `%00` is left out, a `%` that is
 *  no escape stays. */
void ap_query_decode(char *s);

typedef void (*ap_dtc_db_line_fn)(void *ctx, const char *line, size_t len);
/** Split @p buf[0..end) at newlines into lines for @p fn (no newline in
 *  them), then move the rest to the front. @p final: the rest is a last
 *  line without its newline (handed out too). @return the bytes kept.
 *  A rest that fills @p cap (no valid line is that long) is dropped and
 *  *@p dropping set: the next call also drops everything up to and
 *  including the next newline (the tail of that overlong line). */
size_t ap_dtc_db_split(char *buf, size_t end, size_t cap, bool final,
                       ap_dtc_db_line_fn fn, void *ctx, bool *dropping);

/* Who reported what. The category arrays of the report are the merged
 * view (one code once, whoever reported it): events, rules, scripts and
 * the clear conditions read those. The items keep every (code, category,
 * ECU) apart with what the service said about it. */
#define AP_DTC_ITEMS_MAX 48
#define AP_DTC_SRC_MAX   8      /* responders kept (= AP_RESP_ECUS_MAX)   */

typedef enum
{
    AP_DTC_KIND_STORED = 0,     /* confirmed                             */
    AP_DTC_KIND_PENDING,
    AP_DTC_KIND_PERMANENT,
} ap_dtc_kind_t;

typedef struct
{
    char     code[AP_DTC_CODE_LEN];
    uint32_t ecu;               /* responder CAN id; UINT32_MAX = not
                                   told apart (headers were off)         */
    uint8_t  kind;              /* ap_dtc_kind_t                         */
    uint8_t  status;            /* ISO 14229 statusOfDTC; 0 = the service
                                   carries none (OBD-II 03 / 07 / 0A)    */
    uint8_t  severity;          /* WWH-OBD severity and class; 0 = none  */
    bool     j1939;             /* a DM1 / DM2 code: `ecu` is the source
                                   address, `oc` its occurrence count;
                                   kind pending = previously active (DM2) */
    uint8_t  oc;                /* J1939 occurrence count, 127 = n/a     */
} ap_dtc_item_t;

/* J1939 lamp bits (DM1 byte 1) as the report keeps them */
#define AP_DTC_LAMP_MIL 0x01    /* malfunction indicator                 */
#define AP_DTC_LAMP_RSL 0x02    /* red stop                              */
#define AP_DTC_LAMP_AWL 0x04    /* amber warning                         */
#define AP_DTC_LAMP_PL  0x08    /* protect                               */

typedef struct
{
    uint32_t ecu;               /* responder CAN id                      */
    bool     mil;               /* this ECU asks for the lamp            */
    uint8_t  count;             /* the confirmed-code count it reports   */
    bool     j1939;             /* a J1939 controller: `ecu` is its
                                   source address                        */
    uint8_t  lamps;             /* AP_DTC_LAMP_* it asks for             */
} ap_dtc_src_t;

/** The scan report (RAM-only; guarded by the dtc module's own lock).
 *  About 5 KB: it lives in PSRAM statics and is never copied onto a task
 *  stack (ap_dtc_report_json and the small accessors read it in place). */
typedef struct
{
    int64_t  ts_us;             /* completion time (esp_timer clock)     */
    int64_t  ts_epoch;          /* wall clock, 0 when time isn't valid   */
    bool     valid;
    bool     mil;               /* any ECU asks for the lamp             */
    uint8_t  mil_count;         /* summed across responding ECUs         */
    uint8_t  n_ecus;            /* responders (1 when headers off)       */
    char     protocol[8];       /* "obd" | "uds" | "wwh" | "j1939": the
                                   path that answered (the chip's word
                                   when a J1939 vehicle has one too)     */
    bool     j1939;             /* DM1 of a J1939 network folded in      */
    uint8_t  lamps;             /* AP_DTC_LAMP_* any controller asks for */
    uint8_t  n_stored, n_pending, n_permanent, n_new;
    char     stored[AP_DTC_MAX][AP_DTC_CODE_LEN];
    char     pending[AP_DTC_MAX][AP_DTC_CODE_LEN];
    char     permanent[AP_DTC_MAX][AP_DTC_CODE_LEN];
    char     new_codes[AP_DTC_MAX][AP_DTC_CODE_LEN];
    uint8_t  n_items;
    ap_dtc_item_t items[AP_DTC_ITEMS_MAX];
    uint8_t  n_src;
    ap_dtc_src_t src[AP_DTC_SRC_MAX];
    /* freeze frame (mode 02 frame 0, OBD scans only: TASK_dtc §14) */
    bool     frz_present;
    char     frz_dtc[AP_DTC_CODE_LEN];  /* DTCFRZF                       */
    uint32_t frz_ecu;           /* responder CAN id; UINT32_MAX = hdr off */
    uint8_t  n_frz;
    ap_frz_val_t frz[AP_FRZ_MAX];
    char     error[48];         /* last scan error, "" = ok              */
} ap_dtc_report_t;

/* ---- pure: filling a report (autopid_dtc_codec.c, host-tested) ---------- */

/** One code of @p kind as @p ecu reported it: merged into the category
 *  array (once per code) and kept as an item (once per ECU).
 *  @return false when the code is empty or its category array is full
 *  (the code is dropped; a full item table only costs the detail). */
bool ap_dtc_report_add(ap_dtc_report_t *r, ap_dtc_kind_t kind,
                       const char *code, uint32_t ecu, uint8_t status,
                       uint8_t severity);

/** One responder's lamp word (its `0101` / `22F401` answer): kept per
 *  ECU, and folded into `mil` (any), `mil_count` (the sum, saturating)
 *  and `n_ecus`. A responder seen twice keeps its latest word. */
void ap_dtc_report_src(ap_dtc_report_t *r, uint32_t ecu, bool mil,
                       uint8_t count);

/** "stored" / "pending" / "permanent". */
const char *ap_dtc_kind_name(ap_dtc_kind_t kind);

/** One code of a J1939 controller (`SPN110-0`, source address @p sa,
 *  occurrence count @p oc): active (DM1) = a stored code, @p previous
 *  (DM2, previously active) = a pending one, and an item that says so.
 *  @return as ap_dtc_report_add. */
bool ap_dtc_report_add_j1939(ap_dtc_report_t *r, const char *code,
                             uint8_t sa, uint8_t oc, bool previous);

/** One J1939 controller's lamp word (DM1 byte 1 as AP_DTC_LAMP_* bits,
 *  @p count active codes): kept per source, its MIL bit folded into `mil`
 *  as a responder's lamp word is, every bit into `lamps`. */
void ap_dtc_report_src_j1939(ap_dtc_report_t *r, uint8_t sa, uint8_t lamps,
                             uint8_t count);

#ifndef AUTOPID_HOST_TEST
/* DTC engine (autopid_dtc.c: target half; TASK_dtc.md §5) */
void ap_dtc_init(void);                      /* autopid_init context     */
void ap_dtc_apply_settings(const cJSON *settings); /* on_apply context   */
bool ap_dtc_enabled(void);
bool ap_dtc_clear_gate_open(void);           /* dtc_allow_clear          */
/** The path a scan or clear takes NOW: "obd" (services 03 / 07 / 0A, clear
 *  04), "wwh" (19 42 / 19 55, clear 14 FFFF33: the current car's dialect is
 *  uds) or "uds" (`dtc_protocol` = uds: 19 02 on one address pair). */
const char *ap_dtc_path(void);
bool ap_dtc_busy(void);
esp_err_t ap_dtc_scan_start(void);           /* 409-equiv INVALID_STATE  */
void ap_dtc_periodic_check(void);            /* poller loop: start scan
                                                when the period is due   */
/** The last report in a nutshell (any pointer may be NULL). */
void ap_dtc_report_brief(bool *valid, bool *mil, uint8_t *mil_count,
                         uint8_t *n_stored);
/** The stored codes as "P0420,P0171" (what fits @p out_len). */
void ap_dtc_report_stored_csv(char *out, size_t out_len);
cJSON *ap_dtc_report_json(void);             /* the §8 GET "report" obj  */
/** ... plus `desc` {code: text} from the DTC databases (the HTTP view). */
cJSON *ap_dtc_report_json_desc(void);

/** Conditional clear (sync, seconds of bus I/O: NEVER the event
 *  dispatcher; HTTP/CLI/scan-job/script contexts only). Re-reads mode 03
 *  first, evaluates, sends 04, confirms with a second 03.
 *  @param[out] cleared condition held + 44 confirmed
 *  @param[out] before/after stored-code counts around the clear. */
esp_err_t ap_dtc_clear(const char *codes, const char *mode, bool *cleared,
                       uint8_t *before, uint8_t *after, char *err,
                       size_t err_len);

/** Fire-and-forget clear for the event action (dispatcher context must
 *  not block on the bus): spawns the job task, result travels by the
 *  autopid.dtc_clear event. */
esp_err_t ap_dtc_clear_queue(const char *codes, const char *mode);

/* DTC-database store, read on demand (autopid_dtc_db.c + _files.c:
 * TASK_dtc_db §3; since 2026-12-03 nothing of a database stays in RAM:
 * flash at /data/autopid/dtc_db, the card at /sd/autopid/dtc_db) */
void ap_dtc_db_init(void);                   /* autopid_init context     */
void ap_dtc_db_load_all(void);               /* only logs what is stored */
/** Store an upload: on the card when @p to_sd, else in the flash. A
 *  same-name database in the other place goes once the new one is in.
 *  The result says the HTTP status: ESP_ERR_INVALID_ARG / _SIZE (the
 *  input) 400; ESP_ERR_INVALID_STATE (no card, no free place, the file
 *  system busy) 409; ESP_ERR_TIMEOUT (a listing or the read-back refused by
 *  the flash worker) 503; ESP_ERR_NO_MEM and ESP_FAIL (a write that failed:
 *  a full disk or a refused worker, the two are not told apart) 500. */
esp_err_t ap_dtc_db_store(const char *name, bool to_sd, const char *raw,
                          size_t raw_len, int *entries_out,
                          char fmt_out[12], char *err, size_t err_len);
/** Remove @p name from wherever it is stored. */
esp_err_t ap_dtc_db_delete(const char *name, char *err, size_t err_len);
bool ap_dtc_db_lookup(const char *code, char *out, size_t out_cap);
/** The list / search answers: ESP_OK with *out set, ESP_ERR_TIMEOUT when
 *  the flash worker was refused (HTTP 503 "storage busy"), ESP_FAIL when
 *  the flash folder could not be read (500), ESP_ERR_NO_MEM. */
esp_err_t ap_dtc_db_list_json(cJSON **out);
esp_err_t ap_dtc_db_search_json(const char *q, const char *db_name,
                                int offset, int limit, cJSON **out);
/** The report's descriptions in two steps, with no heap block a poll:
 *  ap_dtc_db_ask_begin() hands out room for AP_DTC_DBF_QUERY_MAX codes
 *  (NULL before the init) and holds the store's lock on it; the caller
 *  copies the codes in (full report codes, "P2463-1F" is looked up as
 *  "P2463") and ap_dtc_db_ask_map() adds {"CODE":"desc"} under @p key for
 *  every one of the first @p n with a hit, then lets the lock go. Every
 *  begin needs its map call, with @p n 0 when there is nothing to ask. */
typedef char ap_dtc_code_t[AP_DTC_CODE_LEN];
ap_dtc_code_t *ap_dtc_db_ask_begin(void);
void ap_dtc_db_ask_map(cJSON *parent, const char *key, int n);
/** The descriptions of @p n codes (AP_DTC_DBF_QUERY_MAX at most): @p fn
 *  for each in order, with NULL when no database has it. The files are
 *  read once for all of them, and not at all while the last answer for
 *  the same codes still holds (ap_dtc_desc_cache_holds): the page polls
 *  the report every few seconds. */
typedef void (*ap_dtc_db_desc_fn)(void *ctx, int idx, const char *desc);
void ap_dtc_db_describe(const char (*codes)[AP_DTC_CODE_LEN], int n,
                        ap_dtc_db_desc_fn fn, void *ctx);
/** A store or a delete happened: what was looked up before is asked again. */
void ap_dtc_db_changed(void);

/* the stored files (autopid_dtc_db_files.c) */
#define AP_DTC_DBF_QUERY_MAX (3 * AP_DTC_MAX)

/** One code's hit: its index in the query and the description. Called
 *  inside the flash job: no waiting, no long work. */
typedef void (*ap_dtc_dbf_hit_t)(void *ctx, int idx, const char *desc);

void ap_dtc_dbf_init(void);
void ap_dtc_dbf_lock(void);                  /* around a replace/delete  */
void ap_dtc_dbf_unlock(void);
void ap_dtc_dbf_path(char *buf, size_t cap, const char *name, bool sd);
/** The one listing every call works on (PSRAM, no heap a call): valid
 *  while the caller holds the lock, from its ap_dtc_dbf_enum() on. */
ap_dbf_set_t *ap_dtc_dbf_set(void);
/** List both folders (the card's only when mounted), at most
 *  AP_DTC_DB_MAX by name; hold the lock. ESP_ERR_TIMEOUT when the flash
 *  worker was refused, ESP_FAIL when the flash folder could not be read; a
 *  missing folder and no card are normal, and a card that cannot be
 *  listed leaves the flash databases (`sd_error`). */
esp_err_t ap_dtc_dbf_enum(ap_dbf_set_t *set, const char *match);
/** Read each listed file's header into `entries` (a flash job a /data
 *  file, a card file in line); a file that cannot be opened keeps -1.
 *  ESP_ERR_TIMEOUT when the flash worker was refused. */
esp_err_t ap_dtc_dbf_headers(ap_dbf_set_t *set);

/** ESP_OK, ESP_FAIL (the file was read and its header is wrong) or
 *  ESP_ERR_TIMEOUT (not read: the worker was refused, or the file could
 *  not be opened; that says nothing of the file). */
esp_err_t ap_dtc_dbf_check(const char *name, bool sd, int entries);
/** One stored file, for the jobs of a lookup and of a search: open it
 *  (NULL when it cannot be), read @p len bytes at @p off with one seek
 *  and one read (the pure code's reader; fewer at the file's end, -1 on an
 *  error), and run @p fn for a file: a flash job for /data, in line for
 *  the card (ESP_ERR_NO_MEM when the worker was refused). */
FILE *ap_dtc_dbf_open(const ap_dbf_t *e);
int ap_dtc_dbf_read_at(void *ctx, uint32_t off, char *buf, size_t len);
esp_err_t ap_dtc_dbf_run(const ap_dbf_t *e, esp_err_t (*fn)(void *),
                         void *arg);
/** Look @p n codes up (5 characters, or 5 and "-xx"): each file opened
 *  once in name order (a flash job a /data file, a card file in line), the
 *  first hit of a code wins. */
void ap_dtc_dbf_lookup(const char *const *codes, int n,
                       ap_dtc_dbf_hit_t hit, void *ctx);

/* DTC event glue (autopid_events.c) */
void ap_events_dtc_register(void);           /* sources+actions+values   */
void ap_events_dtc_new_code(const char *code, const char *status,
                            bool mil);
void ap_events_dtc_scan(const ap_dtc_report_t *r, bool ok);
void ap_events_dtc_clear(bool ok, bool cleared, uint8_t before,
                         uint8_t after);
#endif
