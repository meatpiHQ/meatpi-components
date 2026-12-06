/**
 * @file test_session_support.h
 * @brief What the two files of the session suite share: the recorder
 *        backend, the fake digest and the image maker. They are defined in
 *        test_session.c; test_session_sig.c (the signature's tests) uses
 *        them.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "ota_manager_private.h"

typedef struct
{
    int begins;
    int writes;
    int ends;
    int aborts;
    size_t bytes;
    esp_err_t begin_rc;
    esp_err_t write_rc;
    esp_err_t end_rc;
} rec_t;

extern rec_t s_rec;       /* what the recorder backend counted */
extern ota_session_t s_s; /* the session under test */

/* the recorder backend */
esp_err_t rec_begin(void *io, size_t total);
esp_err_t rec_write(void *io, const void *d, size_t l);
esp_err_t rec_end(void *io);
void rec_abort(void *io);

/* a fake digest: the byte sum in out[0..3], the count in out[4..7] */
void rec_hash_reset(void *io);
void rec_hash_update(void *io, const void *d, size_t l);
void rec_hash_final(void *io, uint8_t out[32]);

/** The recorder backend with the fake digest, without the signature's ops. */
extern const ota_session_ops_t HASH_OPS;

extern const char *const WICAN_PREFIXES[2];

/** An image of @p total bytes: the header, the descriptor, then filler. */
void make_image(uint8_t *img, size_t total, uint16_t chip, uint32_t desc_magic,
                const char *name, const char *ver);

/** The digest the fake would compute over @p img. */
void expected_of(const uint8_t *img, size_t n, uint8_t out[32]);
