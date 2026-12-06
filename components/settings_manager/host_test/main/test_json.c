/**
 * @file test_json.c
 * @brief Host unit tests for the two bounded walks over a settings document
 *        (settings_manager_json.c) and for what the manager does with a
 *        document that nests too deep: refused at set, at a restore and at
 *        boot. Storage is the in-memory stub (test_storage_stub.c).
 *
 * The finding behind them (2026-12-03, CVE-2026-67216 of cJSON 1.7.19): a
 * nested value under a key no schema describes made cJSON_Compare() double
 * its time with every level.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"
#include "settings_manager.h"
#include "settings_manager_private.h"
#include "test_storage_stub.h"

/* ---- helpers --------------------------------------------------------------- */

/* a value of @p depth levels: 0 = the number @p leaf, n = {"a": <n - 1>}.
   Built from the inside out, no recursion. */
static cJSON *nest(int depth, double leaf)
{
    cJSON *v = cJSON_CreateNumber(leaf);

    for (int i = 0; i < depth; i++)
    {
        cJSON *o = cJSON_CreateObject();

        cJSON_AddItemToObject(o, "a", v);
        v = o;
    }

    return v;
}

/* {"rate":50,"zz":<a value of @p inner levels>}: a document of inner + 1 */
static cJSON *doc_with(int inner, double leaf)
{
    cJSON *d = cJSON_CreateObject();

    cJSON_AddNumberToObject(d, "rate", 50);
    cJSON_AddItemToObject(d, "zz", nest(inner, leaf));
    return d;
}

static bool depth_ok_str(const char *json, int max_depth)
{
    cJSON *d  = cJSON_Parse(json);
    bool   ok = sm_json_depth_ok(d, max_depth);

    TEST_ASSERT_NOT_NULL_MESSAGE(d, json);
    cJSON_Delete(d);
    return ok;
}

/* ---- the depth walk -------------------------------------------------------- */

void test_json_depth_counts_levels(void)
{
    TEST_ASSERT_TRUE(depth_ok_str("5", 0));          /* a scalar: level 0 */
    TEST_ASSERT_TRUE(depth_ok_str("\"x\"", 0));
    TEST_ASSERT_FALSE(depth_ok_str("{}", 0));        /* a container: one more */
    TEST_ASSERT_TRUE(depth_ok_str("{}", 1));
    TEST_ASSERT_TRUE(depth_ok_str("{\"a\":1,\"b\":\"x\"}", 1));
    TEST_ASSERT_FALSE(depth_ok_str("{\"a\":[1]}", 1));
    TEST_ASSERT_TRUE(depth_ok_str("{\"a\":[1]}", 2));
    TEST_ASSERT_FALSE(depth_ok_str("[[[]]]", 2));
    TEST_ASSERT_TRUE(depth_ok_str("[[[]]]", 3));

    /* the deepest member decides, wherever it sits */
    TEST_ASSERT_FALSE(depth_ok_str("{\"a\":1,\"b\":{\"c\":{\"d\":[]}},\"e\":2}", 3));
    TEST_ASSERT_TRUE(depth_ok_str("{\"a\":1,\"b\":{\"c\":{\"d\":[]}},\"e\":2}", 4));

    /* the shape of the deepest real document: the rules of event_manager */
    TEST_ASSERT_TRUE(depth_ok_str(
        "{\"rules\":[{\"name\":\"r\",\"then\":[{\"do\":\"x\"}]}]}",
        SM_JSON_MAX_DEPTH));
}

void test_json_depth_bound_holds_for_a_deep_document(void)
{
    cJSON *at_cap  = nest(SM_JSON_MAX_DEPTH, 1);
    cJSON *one_too = nest(SM_JSON_MAX_DEPTH + 1, 1);
    cJSON *deep    = nest(60, 1);

    TEST_ASSERT_TRUE(sm_json_depth_ok(at_cap, SM_JSON_MAX_DEPTH));
    TEST_ASSERT_FALSE(sm_json_depth_ok(one_too, SM_JSON_MAX_DEPTH));
    TEST_ASSERT_FALSE(sm_json_depth_ok(deep, SM_JSON_MAX_DEPTH));
    TEST_ASSERT_TRUE(sm_json_depth_ok(deep, 60));

    cJSON_Delete(at_cap);
    cJSON_Delete(one_too);
    cJSON_Delete(deep);
}

/* ---- the compare ----------------------------------------------------------- */

typedef struct
{
    const char *a;
    const char *b;
    bool        equal;
} pair_t;

void test_json_equal_agrees_with_the_library(void)
{
    static const pair_t PAIRS[] =
    {
        { "{\"a\":1,\"b\":\"x\"}", "{\"b\":\"x\",\"a\":1}", true  }, /* order free */
        { "{\"a\":1}",             "{\"a\":2}",             false },
        { "{\"a\":1}",             "{\"a\":1,\"b\":2}",     false }, /* b has more */
        { "{\"a\":1,\"b\":2}",     "{\"a\":1}",             false }, /* a has more */
        { "{\"a\":1}",             "{\"A\":1}",             false }, /* case       */
        { "{\"a\":[1,2,3]}",       "{\"a\":[1,2,3]}",       true  },
        { "{\"a\":[1,2,3]}",       "{\"a\":[3,2,1]}",       false }, /* array order */
        { "{\"a\":[1,2,3]}",       "{\"a\":[1,2]}",         false },
        { "{\"a\":[1,2]}",         "{\"a\":[1,2,3]}",       false },
        { "{\"a\":1.0}",           "{\"a\":1}",             true  },
        { "{\"a\":\"1\"}",         "{\"a\":1}",             false },
        { "{\"a\":null}",          "{\"a\":null}",          true  },
        { "{\"a\":true}",          "{\"a\":false}",         false },
        { "{\"a\":true}",          "{\"a\":true}",          true  },
        { "{\"a\":{}}",            "{\"a\":[]}",            false },
        { "{}",                    "{}",                    true  },
        { "[]",                    "{}",                    false },
        { "{\"a\":\"\"}",          "{\"a\":\"\"}",          true  },
        { "{\"a\":\"x\"}",         "{\"a\":\"y\"}",         false },
        { "{\"a\":{\"b\":{\"c\":[{\"d\":1},{\"e\":[]}]}}}",
          "{\"a\":{\"b\":{\"c\":[{\"d\":1},{\"e\":[]}]}}}",  true  },
        { "{\"a\":{\"b\":{\"c\":[{\"d\":1},{\"e\":[]}]}}}",
          "{\"a\":{\"b\":{\"c\":[{\"d\":1},{\"e\":[0]}]}}}", false },
        { "{\"s\":[{\"name\":\"obd0\",\"port\":35000,\"enabled\":true}]}",
          "{\"s\":[{\"enabled\":true,\"port\":35000,\"name\":\"obd0\"}]}", true },
    };

    for (size_t i = 0; i < sizeof(PAIRS) / sizeof(PAIRS[0]); i++)
    {
        cJSON *a = cJSON_Parse(PAIRS[i].a);
        cJSON *b = cJSON_Parse(PAIRS[i].b);

        TEST_ASSERT_NOT_NULL_MESSAGE(a, PAIRS[i].a);
        TEST_ASSERT_NOT_NULL_MESSAGE(b, PAIRS[i].b);
        TEST_ASSERT_EQUAL_MESSAGE(PAIRS[i].equal, sm_json_equal(a, b), PAIRS[i].a);
        TEST_ASSERT_EQUAL_MESSAGE(PAIRS[i].equal, sm_json_equal(b, a), PAIRS[i].b);
        /* the library's verdict, on documents small enough for it */
        TEST_ASSERT_EQUAL_MESSAGE(cJSON_Compare(a, b, true) ? true : false,
                                  sm_json_equal(a, b), PAIRS[i].a);
        cJSON_Delete(a);
        cJSON_Delete(b);
    }

    TEST_ASSERT_FALSE(sm_json_equal(NULL, NULL));

    /* The one place the two differ: a name that an object holds twice. The
       library looks every member up by name from both sides and so calls
       {"a":1,"a":1} equal to {"a":1}; the manager also counts the members,
       and two texts that differ are a change to save. A document equal to
       itself, duplicates and all, stays equal. */
    cJSON *twice = cJSON_Parse("{\"a\":1,\"a\":1}");
    cJSON *again = cJSON_Parse("{\"a\":1,\"a\":1}");
    cJSON *once  = cJSON_Parse("{\"a\":1}");

    TEST_ASSERT_NOT_NULL(twice);
    TEST_ASSERT_NOT_NULL(again);
    TEST_ASSERT_NOT_NULL(once);
    TEST_ASSERT_TRUE(cJSON_Compare(twice, once, true));
    TEST_ASSERT_FALSE(sm_json_equal(twice, once));
    TEST_ASSERT_FALSE(sm_json_equal(once, twice));
    TEST_ASSERT_TRUE(sm_json_equal(twice, again));

    /* the public name other components compare with: the same walk */
    TEST_ASSERT_TRUE(settings_manager_json_equal(twice, again));
    TEST_ASSERT_FALSE(settings_manager_json_equal(twice, once));
    TEST_ASSERT_FALSE(settings_manager_json_equal(NULL, once));
    cJSON_Delete(twice);
    cJSON_Delete(again);
    cJSON_Delete(once);
}

/* 60 levels: a compare that walked every pair twice per level would need
   2^60 walks and never return. This one returns at once. */
void test_json_equal_visits_a_member_once(void)
{
    cJSON *a    = nest(60, 1);
    cJSON *b    = nest(60, 1);
    cJSON *diff = nest(60, 2);

    TEST_ASSERT_TRUE(sm_json_equal_within(a, b, 64));
    TEST_ASSERT_FALSE(sm_json_equal_within(a, diff, 64));

    /* past the manager's own bound two documents are never equal */
    TEST_ASSERT_FALSE(sm_json_equal(a, b));
    TEST_ASSERT_FALSE(sm_json_equal_within(a, b, 59));

    cJSON_Delete(a);
    cJSON_Delete(b);
    cJSON_Delete(diff);
}

/* ---- the manager with a document that nests too deep ---------------------- */

static const char *SCHEMA =
"{"
  "\"type\":\"object\","
  "\"properties\":{"
    "\"rate\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":100,\"default\":50}"
  "}"
"}";

static cJSON *s_applied;

static esp_err_t on_apply(const cJSON *settings)
{
    cJSON_Delete(s_applied);
    s_applied = cJSON_Duplicate(settings, true);
    return ESP_OK;
}

static void fixture(void)
{
    sm_stub_reset();
    cJSON_Delete(s_applied);
    s_applied = NULL;
    settings_manager_stop();
    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_init());

    settings_descriptor_t d =
    {
        .name     = "deep",
        .version  = 1,
        .schema   = SCHEMA,
        .on_apply = on_apply,
    };

    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_register(&d));
}

void test_set_refuses_a_document_nested_too_deep(void)
{
    fixture();
    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_start());

    int   saves = sm_stub_save_count();
    char  err[SM_ERR_LEN] = "";
    bool  changed = true;
    cJSON *bad = doc_with(SM_JSON_MAX_DEPTH, 1);     /* one level too many */

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      settings_manager_set("deep", bad, err, sizeof(err), &changed));
    TEST_ASSERT_EQUAL_STRING("settings nested deeper than 12 levels", err);
    TEST_ASSERT_FALSE(changed);
    TEST_ASSERT_EQUAL(saves, sm_stub_save_count());   /* nothing written */
    cJSON_Delete(bad);

    /* what the manager holds is what it held before */
    cJSON *now = NULL;

    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_get("deep", &now));
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(now, "zz"));
    cJSON_Delete(now);
    TEST_ASSERT_FALSE(settings_manager_is_pending_reboot("deep"));
}

void test_set_takes_a_document_at_the_bound_and_compares_it(void)
{
    fixture();
    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_start());

    int   saves = sm_stub_save_count();
    bool  changed = false;
    cJSON *ok = doc_with(SM_JSON_MAX_DEPTH - 1, 1);  /* exactly the bound */

    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_set("deep", ok, NULL, 0, &changed));
    TEST_ASSERT_TRUE(changed);
    TEST_ASSERT_EQUAL(saves + 1, sm_stub_save_count());
    TEST_ASSERT_TRUE(settings_manager_is_pending_reboot("deep"));

    /* the same document again: found equal, no write */
    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_set("deep", ok, NULL, 0, &changed));
    TEST_ASSERT_FALSE(changed);
    TEST_ASSERT_EQUAL(saves + 1, sm_stub_save_count());
    cJSON_Delete(ok);

    /* one leaf differs at the bottom: a change */
    cJSON *other = doc_with(SM_JSON_MAX_DEPTH - 1, 2);

    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_set("deep", other, NULL, 0, &changed));
    TEST_ASSERT_TRUE(changed);
    cJSON_Delete(other);
}

void test_restore_refuses_a_document_nested_too_deep(void)
{
    fixture();
    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_start());

    int   saves = sm_stub_save_count();
    char  err[SM_ERR_LEN] = "";
    bool  changed = false;
    cJSON *bad = doc_with(SM_JSON_MAX_DEPTH, 1);

    /* the dry run of a restore, then the restore itself */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      settings_manager_restore("deep", 1, bad, true, err,
                                               sizeof(err), &changed));
    TEST_ASSERT_EQUAL_STRING("settings nested deeper than 12 levels", err);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      settings_manager_restore("deep", 1, bad, false, err,
                                               sizeof(err), &changed));
    TEST_ASSERT_FALSE(changed);
    TEST_ASSERT_EQUAL(saves, sm_stub_save_count());
    cJSON_Delete(bad);
}

/* a unit that stored such a document before the bound existed: the boot pass
   drops it for the defaults (the standard's boot step 3), once */
void test_boot_drops_a_stored_document_nested_too_deep(void)
{
    fixture();

    cJSON *bad = doc_with(20, 1);
    char  *txt = cJSON_PrintUnformatted(bad);

    sm_stub_put("deep", 1, txt);
    free(txt);
    cJSON_Delete(bad);

    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_start());

    const cJSON *rate = cJSON_GetObjectItemCaseSensitive(s_applied, "rate");

    TEST_ASSERT_TRUE(cJSON_IsNumber(rate));
    TEST_ASSERT_EQUAL(50, (int)rate->valuedouble);
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(s_applied, "zz"));
    TEST_ASSERT_FALSE(settings_manager_is_pending_reboot("deep"));

    /* and the stored file is the defaults now */
    uint32_t ver    = 0;
    cJSON   *stored = sm_stub_read("deep", &ver);

    TEST_ASSERT_NOT_NULL(stored);
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(stored, "zz"));
    cJSON_Delete(stored);
}
