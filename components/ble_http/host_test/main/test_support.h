/**
 * @file test_support.h
 * @brief What the two files of ble_http's host suite share: the fake HTTP
 *        side, the capturing emit and the helpers that feed the core. They
 *        are defined in test_main.c; test_link.c uses them.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ble_http_core.h"

/* the fake HTTP side: what it was asked, and what it answers */
typedef struct
{
    int   open_calls, write_calls, fetch_calls, read_calls, close_calls;
    bleh_req_t last_req;
    uint8_t body[70000];
    size_t body_len;
    esp_err_t open_rc, write_rc, fetch_rc;
    int status;
    const char *ct;
    int64_t len;
    const uint8_t *rsp;
    size_t rsp_len, rsp_off, rsp_chunk;
    bool read_fail;
} fake_http_t;

extern fake_http_t F;

/* the capturing emit: every frame the core sent, parsed into a list */
typedef struct
{
    bleh_hdr_t hdr;
    uint8_t payload[BLEH_FRAME_MAX];
} cap_frame_t;

extern cap_frame_t E[192];
extern int E_n;

extern bleh_core_t C;    /* the core under test */
extern uint8_t BODY_CTR; /* the counter the fake app puts on REQ_BODY */

/** The fake, the list and the core as new; the link on indications. */
void reset_all(void);

/** Stream the whole active response; stops when the window blocks it. */
void drain(uint32_t now);

/* frames from the app to the core */
void feed(uint8_t type, uint8_t flags, uint16_t seq, const void *p, size_t n,
          uint32_t now);
void feed_req(uint16_t seq, const char *json, uint32_t now);
void feed_body(uint16_t seq, const void *p, size_t n, bool last, uint32_t now);
void feed_credit(uint16_t seq, uint32_t v, uint32_t now);

/** How many captured frames are of @p type. */
int count_type(uint8_t type);

/** The payload of captured frame @p i as a string (one static buffer). */
const char *rsp_json(int i);
