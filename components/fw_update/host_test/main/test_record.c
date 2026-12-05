/**
 * @file test_record.c
 * @brief Host tests for fw_update's job record: its codec, the boot decision
 *        table (what a start does with the record it finds) and the words
 *        for a job's state. Run from test_main.c.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "fw_update_core.h"
#include "fw_update_record.h"

void test_record_codec(void)
{
    fwu_record_t r;

    TEST_ASSERT_EQUAL(FWU_RECORD_LEN, sizeof(r));
    memset(&r, 0, sizeof(r));
    r.job_id = 7;
    r.state = FW_JOB_REBOOTING;
    r.slot_subtype = 0x11;
    snprintf(r.from_version, sizeof(r.from_version), "6.0.3");
    snprintf(r.to_version, sizeof(r.to_version), "6.1.0");
    TEST_ASSERT_FALSE(fwu_record_valid(&r));
    fwu_record_seal(&r);
    TEST_ASSERT_TRUE(fwu_record_valid(&r));
    TEST_ASSERT_EQUAL_HEX32(FWU_RECORD_MAGIC, r.magic);
    TEST_ASSERT_EQUAL(1, r.version);

    r.to_version[0] = '7'; /* a flipped byte */
    TEST_ASSERT_FALSE(fwu_record_valid(&r));
    r.to_version[0] = '6';
    TEST_ASSERT_TRUE(fwu_record_valid(&r));
    r.version = 2;
    TEST_ASSERT_FALSE(fwu_record_valid(&r));
    fwu_record_seal(&r); /* seal pins the version */
    TEST_ASSERT_TRUE(fwu_record_valid(&r));
    r.len = 100;
    TEST_ASSERT_FALSE(fwu_record_valid(&r));
    TEST_ASSERT_FALSE(fwu_record_valid(NULL));

    /* a known CRC-32 vector */
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, fwu_crc32((const uint8_t *)"123456789", 9));
}

void test_boot_decision_table(void)
{
    fwu_boot_in_t in;

    memset(&in, 0, sizeof(in));
    TEST_ASSERT_EQUAL(FWU_BOOT_NOTHING, fwu_boot_decide(&in));
    TEST_ASSERT_EQUAL(FWU_BOOT_NOTHING, fwu_boot_decide(NULL));

    in.have_record = true;
    in.rec_state = FW_JOB_VERIFIED;
    TEST_ASSERT_EQUAL(FWU_BOOT_NOTHING, fwu_boot_decide(&in));

    /* the new image is not running: the bootloader fell back */
    in.rec_state = FW_JOB_REBOOTING;
    in.rec_slot = 0x11;
    in.running_slot = 0x10;
    in.last_invalid_known = true;
    in.last_invalid_slot = 0x11;
    TEST_ASSERT_EQUAL(FWU_BOOT_WRITE_ROLLED_BACK_BL, fwu_boot_decide(&in));

    /* or it never ran at all */
    in.last_invalid_known = false;
    TEST_ASSERT_EQUAL(FWU_BOOT_WRITE_BOOT_FAILED, fwu_boot_decide(&in));
    in.last_invalid_known = true;
    in.last_invalid_slot = 0x10;
    TEST_ASSERT_EQUAL(FWU_BOOT_WRITE_BOOT_FAILED, fwu_boot_decide(&in));

    /* the first boot of the new image: pending */
    in.running_slot = 0x11;
    in.latest_planned = true;
    in.latest_reason = FWU_REASON_OTA_APPLY;
    TEST_ASSERT_EQUAL(FWU_BOOT_KEEP_PENDING, fwu_boot_decide(&in));

    /* the partition rewrite's restart inside the first second: pending */
    in.latest_reason = FWU_REASON_PARTITION_MIGRATE;
    TEST_ASSERT_EQUAL(FWU_BOOT_KEEP_PENDING, fwu_boot_decide(&in));

    /* a layout-changing job is confirmed at its first boot */
    in.rec_flags = FWU_FLAG_LAYOUT_CHANGED;
    in.latest_reason = FWU_REASON_OTA_APPLY;
    TEST_ASSERT_EQUAL(FWU_BOOT_WRITE_VERIFIED, fwu_boot_decide(&in));
    in.rec_flags = 0;

    /* a settings submit two minutes in: the run was operated */
    in.latest_reason = 2; /* CONFIG_APPLY */
    TEST_ASSERT_EQUAL(FWU_BOOT_WRITE_VERIFIED, fwu_boot_decide(&in));

    /* a rollback or a park retry says nothing */
    in.latest_reason = FWU_REASON_OTA_ROLLBACK;
    TEST_ASSERT_EQUAL(FWU_BOOT_KEEP_PENDING, fwu_boot_decide(&in));
    in.latest_reason = FWU_REASON_PARK_RETRY;
    in.brake_parks = true;
    TEST_ASSERT_EQUAL(FWU_BOOT_ROLLBACK_APP, fwu_boot_decide(&in));

    /* three quick crashes: roll back; one crash: pending */
    in.latest_planned = false;
    in.latest_reason = 0;
    TEST_ASSERT_EQUAL(FWU_BOOT_ROLLBACK_APP, fwu_boot_decide(&in));
    in.brake_parks = false;
    TEST_ASSERT_EQUAL(FWU_BOOT_KEEP_PENDING, fwu_boot_decide(&in));

    /* a layout-changing job is never rolled back */
    in.brake_parks = true;
    in.rec_flags = FWU_FLAG_LAYOUT_CHANGED;
    TEST_ASSERT_EQUAL(FWU_BOOT_WRITE_VERIFIED, fwu_boot_decide(&in));

    /* the firmware that crashed went back to this one, and its image
       still sits in its slot, marked invalid: seen once */
    memset(&in, 0, sizeof(in));
    in.have_record = true;
    in.rec_state = FW_JOB_ROLLED_BACK;
    in.rec_by = FWU_BY_APP;
    in.rec_slot = 0x11;
    in.running_slot = 0x10;
    in.last_invalid_known = true;
    in.last_invalid_slot = 0x11;
    TEST_ASSERT_EQUAL(FWU_BOOT_SEEN_ROLLED_BACK_APP, fwu_boot_decide(&in));
    in.brake_parks = true;      /* whatever the brake says about this run */
    TEST_ASSERT_EQUAL(FWU_BOOT_SEEN_ROLLED_BACK_APP, fwu_boot_decide(&in));
    in.rec_flags = FWU_FLAG_ROLLBACK_SEEN;
    TEST_ASSERT_EQUAL(FWU_BOOT_NOTHING, fwu_boot_decide(&in));

    /* an old record (the bench of 2026-12-04: a rollback of days ago, a
       plain upload, and the unit runs from the other slot): no slot is
       invalid any more, or another one is. Marked, not told. */
    in.rec_flags = 0;
    in.last_invalid_known = false;
    TEST_ASSERT_EQUAL(FWU_BOOT_MARK_ROLLBACK_OLD, fwu_boot_decide(&in));
    in.last_invalid_known = true;
    in.last_invalid_slot = 0x10;
    TEST_ASSERT_EQUAL(FWU_BOOT_MARK_ROLLBACK_OLD, fwu_boot_decide(&in));

    /* an image was written over the one that went back, and it runs */
    in.last_invalid_slot = 0x11;
    in.running_slot = 0x11;
    TEST_ASSERT_EQUAL(FWU_BOOT_MARK_ROLLBACK_OLD, fwu_boot_decide(&in));
    in.rec_flags = FWU_FLAG_ROLLBACK_SEEN;
    TEST_ASSERT_EQUAL(FWU_BOOT_NOTHING, fwu_boot_decide(&in));

    /* the bootloader's fallback is written by this firmware itself */
    in.rec_flags = 0;
    in.running_slot = 0x10;
    in.rec_by = FWU_BY_BOOTLOADER;
    TEST_ASSERT_EQUAL(FWU_BOOT_NOTHING, fwu_boot_decide(&in));
}

void test_state_words(void)
{
    TEST_ASSERT_EQUAL_STRING("pending_verify", fwu_job_state_str(FW_JOB_PENDING_VERIFY));
    TEST_ASSERT_EQUAL_STRING("rolled_back", fwu_job_state_str(FW_JOB_ROLLED_BACK));
    TEST_ASSERT_EQUAL_STRING("idle", fwu_job_state_str(FW_JOB_IDLE));
    TEST_ASSERT_EQUAL_STRING("bootloader", fwu_by_str(FWU_BY_BOOTLOADER));
    TEST_ASSERT_EQUAL_STRING("app", fwu_by_str(FWU_BY_APP));
    TEST_ASSERT_EQUAL_STRING("", fwu_by_str(FWU_BY_NONE));
}
